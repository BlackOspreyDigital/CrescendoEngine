#include "ProjectShaderValidation.hpp"

#include <spirv-tools/libspirv.h>
#include <spirv/unified1/spirv.hpp11>

#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Crescendo {
namespace {

using spv::BuiltIn;
using spv::Decoration;
using spv::Dim;
using spv::Op;
using spv::StorageClass;
using Instruction = spv_parsed_instruction_t;

enum class Stage { Vertex, Fragment };

struct Decorations {
    std::optional<uint32_t> location;
    std::optional<BuiltIn> builtin;
    std::optional<uint32_t> offset;
    std::optional<uint32_t> matrixStride;
    std::optional<uint32_t> arrayStride;
    std::optional<uint32_t> binding;
    std::optional<uint32_t> descriptorSet;
    bool block = false;
    bool colMajor = false;
};

struct Type {
    Op op = Op::OpNop;
    uint32_t element = 0;
    uint32_t extent = 0;
    uint32_t dim = 0;
    uint32_t depth = 0;
    uint32_t arrayed = 0;
    uint32_t multisampled = 0;
    uint32_t sampled = 0;
    uint32_t format = 0;
};

struct Variable {
    uint32_t id;
    uint32_t pointerType;
    StorageClass storage;
};

uint64_t MemberKey(uint32_t type, uint32_t index) {
    return (static_cast<uint64_t>(type) << 32) | index;
}

bool OperandStringIs(const Instruction& instruction, uint16_t index, std::string_view value) {
    const auto& operand = instruction.operands[index];
    if (operand.num_words != value.size() / 4 + 1)
        return false;
    for (std::size_t i = 0; i <= value.size(); ++i) {
        const auto byte = static_cast<unsigned char>(instruction.words[operand.offset + i / 4] >> (8 * (i % 4)));
        if (byte != (i == value.size() ? 0 : static_cast<unsigned char>(value[i])))
            return false;
    }
    return true;
}

bool SetOnce(bool& flag) {
    if (flag)
        return false;
    flag = true;
    return true;
}

class ModuleInterface {
public:
    explicit ModuleInterface(Stage stage) : stage_(stage) {}

    std::string Reflect(spv_const_context context, const std::vector<uint32_t>& words) {
        // Binary validation has already checked the grammar, operand counts and IDs.
        // The parser gives us native-endian instructions and actual ID operands.
        const auto result = spvBinaryParse(context, this, words.data(), words.size(), nullptr,
            [](void* self, const Instruction* instruction) {
                auto& module = *static_cast<ModuleInterface*>(self);
                return module.Read(*instruction) ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }, nullptr);
        if (result != SPV_SUCCESS)
            return ReflectionFailure();
        if (!CheckInterface())
            return ReflectionFailure();
        if (perVertexBlock_ != 0 && spvBinaryParse(context, this, words.data(), words.size(), nullptr,
            [](void* self, const Instruction* instruction) {
                auto& module = *static_cast<ModuleInterface*>(self);
                return module.CheckPerVertexUse(*instruction) ? SPV_SUCCESS : SPV_ERROR_INVALID_DATA;
            }, nullptr) != SPV_SUCCESS)
            return ReflectionFailure();
        return {};
    }

    bool HasMeshUv() const { return meshUv_; }
    bool HasVaryingUv() const { return varyingUv_; }
    uint32_t TextureBindings() const { return textureBindings_; }

private:
    bool Fail(const char* message) {
        error_ = message;
        return false;
    }

    std::string ReflectionFailure() const {
        return error_ ? std::string("Project Graphics ABI v1: ") + error_
                      : "SPIR-V reflection could not parse the validated module";
    }

    bool Read(const Instruction& instruction) {
        const auto* w = instruction.words;
        const auto op = static_cast<Op>(instruction.opcode);
        switch (op) {
            case Op::OpCapability:
                return w[1] == static_cast<uint32_t>(spv::Capability::Shader) ||
                       Fail("only the core Shader capability is allowed");
            case Op::OpExtension:
                return Fail("SPIR-V extensions are not allowed");
            case Op::OpExtInstImport:
                return OperandStringIs(instruction, 1, "GLSL.std.450") ||
                       Fail("only GLSL.std.450 extended instructions are allowed");
            case Op::OpMemoryModel:
                return (w[1] == static_cast<uint32_t>(spv::AddressingModel::Logical) &&
                        w[2] == static_cast<uint32_t>(spv::MemoryModel::GLSL450)) ||
                       Fail("Logical GLSL450 memory model is required");
            case Op::OpEntryPoint: {
                const auto model = stage_ == Stage::Vertex ? spv::ExecutionModel::Vertex : spv::ExecutionModel::Fragment;
                if (entryPoint_ != 0 || w[1] != static_cast<uint32_t>(model) || !OperandStringIs(instruction, 2, "main"))
                    return Fail("exactly one entry point named main for the requested stage is required");
                entryPoint_ = w[2];
                for (uint16_t i = 3; i < instruction.num_operands; ++i)
                    entryInterface_.insert(w[instruction.operands[i].offset]);
                break;
            }
            case Op::OpExecutionMode:
                return (stage_ == Stage::Fragment && w[1] == entryPoint_ &&
                        w[2] == static_cast<uint32_t>(spv::ExecutionMode::OriginUpperLeft)) ||
                       Fail("only fragment OriginUpperLeft execution mode is allowed");
            case Op::OpExecutionModeId:
                return Fail("ID-based execution modes are not allowed");
            case Op::OpDecorationGroup:
            case Op::OpGroupDecorate:
            case Op::OpGroupMemberDecorate:
            case Op::OpDecorateId:
            case Op::OpDecorateString:
            case Op::OpMemberDecorateString:
                return Fail("grouped, ID-based and string decorations are not allowed");
            case Op::OpDecorate:
            case Op::OpMemberDecorate:
                return ReadDecoration(op == Op::OpMemberDecorate, w);
            case Op::OpSpecConstantTrue:
            case Op::OpSpecConstantFalse:
            case Op::OpSpecConstant:
            case Op::OpSpecConstantComposite:
            case Op::OpSpecConstantOp:
                return Fail("specialization constants are not allowed");
            case Op::OpTypeImage:
                types_.emplace(w[1], Type{op, w[2], 0, w[3], w[4], w[5], w[6], w[7], w[8]});
                break;
            case Op::OpTypeSampler:
                return Fail("separate sampler descriptors are not allowed; use combined sampler2D");
            // Vulkan does not use the image type's Depth operand to enforce
            // comparison sampling. The project's textures are color views
            // paired with a non-comparison sampler regardless of that operand.
            case Op::OpImageSampleDrefImplicitLod:
            case Op::OpImageSampleDrefExplicitLod:
            case Op::OpImageSampleProjDrefImplicitLod:
            case Op::OpImageSampleProjDrefExplicitLod:
            case Op::OpImageDrefGather:
                return Fail("depth comparison sampling is not supported by project textures");
            case Op::OpTypeSampledImage:
                types_.emplace(w[1], Type{op, w[2], 0});
                break;
            case Op::OpVariable: {
                const auto storage = static_cast<StorageClass>(w[3]);
                switch (storage) {
                    case StorageClass::Input:
                    case StorageClass::Output:
                    case StorageClass::PushConstant:
                    case StorageClass::UniformConstant:
                        variables_.push_back({w[2], w[1], storage});
                        break;
                    case StorageClass::Uniform:
                    case StorageClass::StorageBuffer:
                        return Fail("descriptor resources other than set 0 sampler2D are not allowed");
                    case StorageClass::Function:
                    case StorageClass::Private:
                        break;
                    default:
                        return Fail("unsupported variable storage class");
                }
                break;
            }
            case Op::OpTypeFloat:
                types_.emplace(w[1], Type{op, 0, w[2]});
                break;
            case Op::OpTypeInt:
                types_.emplace(w[1], Type{op, w[3], w[2]});
                break;
            case Op::OpTypeVector:
            case Op::OpTypeMatrix:
            case Op::OpTypeArray:
                types_.emplace(w[1], Type{op, w[2], w[3]});
                break;
            case Op::OpTypePointer:
                types_.emplace(w[1], Type{op, w[3]});
                break;
            case Op::OpTypeStruct:
                structs_.emplace(w[1], std::vector<uint32_t>(w + 2, w + instruction.num_words));
                break;
            case Op::OpConstant:
                if (instruction.num_words == 4)
                    constants_.emplace(w[2], w[3]);
                break;
            case Op::OpConstantNull:
                constants_.emplace(w[2], 0);
                break;
            default:
                break;
        }
        return true;
    }

    bool ReadDecoration(bool member, const uint32_t* words) {
        const auto* w = words + (member ? 3 : 2);
        const auto decoration = static_cast<Decoration>(w[0]);
        switch (decoration) {
            case Decoration::RelaxedPrecision:
            case Decoration::NoContraction:
            case Decoration::Invariant:
                return true;
            case Decoration::Binding:
            case Decoration::DescriptorSet:
                if (member)
                    return Fail("descriptor decorations are not allowed on block members");
                break;
            case Decoration::SpecId:
                return Fail("specialization constants are not allowed");
            case Decoration::RowMajor:
                return Fail("push-constant layout must be column-major");
            default:
                break;
        }

        auto& d = member ? memberDecorations_[MemberKey(words[1], words[2])] : decorations_[words[1]];
        switch (decoration) {
            case Decoration::Block: d.block = true; break;
            case Decoration::ColMajor: d.colMajor = true; break;
            case Decoration::Location: d.location = w[1]; break;
            case Decoration::Binding: d.binding = w[1]; break;
            case Decoration::DescriptorSet: d.descriptorSet = w[1]; break;
            case Decoration::Offset: d.offset = w[1]; break;
            case Decoration::MatrixStride: d.matrixStride = w[1]; break;
            case Decoration::ArrayStride: d.arrayStride = w[1]; break;
            case Decoration::BuiltIn: {
                const auto builtin = static_cast<BuiltIn>(w[1]);
                if (stage_ != Stage::Vertex || (builtin != BuiltIn::Position &&
                    !(member && (builtin == BuiltIn::PointSize || builtin == BuiltIn::ClipDistance ||
                                 builtin == BuiltIn::CullDistance))))
                    return Fail("unsupported built-in interface");
                d.builtin = builtin;
                break;
            }
            default:
                return Fail("unsupported SPIR-V decoration");
        }
        return true;
    }

    bool CheckInterface() {
        if (entryPoint_ == 0)
            return Fail("exactly one entry point named main for the requested stage is required");

        for (const auto& var : variables_) {
            const uint32_t type = TypeOf(var.pointerType).element;
            if (var.storage == StorageClass::PushConstant) {
                if (!SetOnce(pushConstant_) || !CheckPushConstant(type))
                    return Fail("push-constant layout must be mat4 at offset 0 (column-major, stride 16) and uvec4[4] at offset 64 (stride 16)");
                continue;
            }
            if (var.storage == StorageClass::UniformConstant) {
                if (!CheckTextureDescriptor(var, type))
                    return false;
                continue;
            }
            if (entryInterface_.count(var.id) == 0)
                return Fail("input and output declarations must be listed in the entry-point interface");
            const auto& d = DecorationsOf(var.id);
            if (d.binding || d.descriptorSet)
                return Fail("descriptor decorations are only allowed on sampler descriptors");
            const bool input = var.storage == StorageClass::Input;
            if (d.location && !d.builtin) {
                const auto location = *d.location;
                if (stage_ == Stage::Vertex && input) {
                    if (location == 0 && IsFloatVector(type, 3) && SetOnce(positionInput_))
                        continue;
                    if (location == 3 && IsFloatVector(type, 2) && SetOnce(meshUv_))
                        continue;
                    return Fail("vertex inputs must be vec3 at location 0 and optionally vec2 at location 3");
                }
                if (stage_ == Stage::Fragment && !input) {
                    if (location == 0 && IsFloatVector(type, 4) && SetOnce(colorOutput_))
                        continue;
                    return Fail("fragment output must be vec4 at location 0");
                }
                if (location == 0 && IsFloatVector(type, 2) && SetOnce(varyingUv_))
                    continue;
                return Fail("the only allowed stage varying is vec2 at location 0");
            }
            if (stage_ == Stage::Vertex && !input && !d.location && CheckPerVertex(var, type, d))
                continue;
            return Fail("unsupported built-in or undecorated stage interface");
        }

        if (stage_ == Stage::Vertex) {
            if (!positionInput_ || !positionOutput_)
                return Fail("vertex requires a vec3 at location 0 and a Position output");
            if (!pushConstant_)
                return Fail("vertex requires the ProjectDraw push-constant block");
        } else if (!colorOutput_) {
            return Fail("fragment requires a vec4 output at location 0");
        }
        return true;
    }

    bool CheckTextureDescriptor(const Variable& var, uint32_t pointee) {
        const auto& d = DecorationsOf(var.id);
        if (d.location || d.builtin)
            return Fail("sampler descriptors cannot carry location or built-in decorations");
        if (!d.descriptorSet || *d.descriptorSet != 0)
            return Fail("sampler descriptors must use descriptor set 0");
        if (!d.binding || *d.binding >= ProjectTextureSlotCount)
            return Fail("sampler descriptor binding must be in [0, 4)");
        const auto sampled = TypeOf(pointee);
        if (sampled.op != Op::OpTypeSampledImage)
            return Fail("descriptor must be a combined sampler2D");
        const auto image = TypeOf(sampled.element);
        if (image.op != Op::OpTypeImage || !IsFloat(image.element) ||
            image.dim != static_cast<uint32_t>(Dim::Dim2D) || image.depth != 0 ||
            image.arrayed != 0 || image.multisampled != 0 || image.sampled != 1 || image.format != 0)
            return Fail("descriptor must be a non-array, non-multisampled 2D float sampler2D");
        const uint32_t bit = 1u << *d.binding;
        if (textureBindings_ & bit)
            return Fail("duplicate sampler descriptor binding");
        textureBindings_ |= bit;
        return true;
    }

    bool CheckPushConstant(uint32_t type) const {
        const auto members = structs_.find(type);
        if (members == structs_.end() || !DecorationsOf(type).block || members->second.size() != 2)
            return false;
        const auto matrix = TypeOf(members->second[0]);
        const auto& matrixLayout = MemberDecorationsOf(type, 0);
        if (matrix.op != Op::OpTypeMatrix || matrix.extent != 4 || !IsFloatVector(matrix.element, 4) ||
            matrixLayout.offset != 0u || !matrixLayout.colMajor || matrixLayout.matrixStride != 16u)
            return false;
        const uint32_t arrayId = members->second[1];
        const auto array = TypeOf(arrayId);
        if (!IsArray(array, 4) || MemberDecorationsOf(type, 1).offset != 64u ||
            DecorationsOf(arrayId).arrayStride != 16u)
            return false;
        const auto vector = TypeOf(array.element);
        const auto scalar = TypeOf(vector.element);
        return vector.op == Op::OpTypeVector && vector.extent == 4 &&
               scalar.op == Op::OpTypeInt && scalar.extent == 32 && scalar.element == 0;
    }

    bool CheckPerVertex(const Variable& var, uint32_t type, const Decorations& d) {
        if (d.builtin)
            return *d.builtin == BuiltIn::Position && IsFloatVector(type, 4) && SetOnce(positionOutput_);
        const auto members = structs_.find(type);
        if (members == structs_.end() || !DecorationsOf(type).block)
            return false;
        bool position = false;
        bool pointSize = false;
        bool clipDistance = false;
        bool cullDistance = false;
        uint32_t positionMember = 0;
        for (uint32_t i = 0; i < members->second.size(); ++i) {
            const auto& decoration = MemberDecorationsOf(type, i);
            if (!decoration.builtin || decoration.location)
                return false;
            const uint32_t memberType = members->second[i];
            switch (*decoration.builtin) {
                case BuiltIn::Position:
                    if (!IsFloatVector(memberType, 4) || !SetOnce(position))
                        return false;
                    positionMember = i;
                    break;
                case BuiltIn::PointSize:
                    if (!IsFloat(memberType) || !SetOnce(pointSize))
                        return false;
                    break;
                case BuiltIn::ClipDistance:
                case BuiltIn::CullDistance: {
                    const auto array = TypeOf(memberType);
                    auto& seen = *decoration.builtin == BuiltIn::ClipDistance ? clipDistance : cullDistance;
                    if (!IsArray(array, 1) || !IsFloat(array.element) || !SetOnce(seen))
                        return false;
                    break;
                }
                default:
                    return false;
            }
        }
        if (!position || !SetOnce(positionOutput_))
            return false;
        if (pointSize || clipDistance || cullDistance) {
            perVertexBlock_ = var.id;
            positionMember_ = positionMember;
        }
        return true;
    }

    bool CheckPerVertexUse(const Instruction& instruction) {
        // glslc's default gl_PerVertex declares inactive PointSize/ClipDistance/CullDistance.
        // To keep those declarations inactive, only allow pointers taken directly to Position;
        // an alias of the whole block (or a whole-block load/store) cannot be proven safe here.
        const auto op = static_cast<Op>(instruction.opcode);
        if (op == Op::OpName || op == Op::OpDecorate || op == Op::OpEntryPoint)
            return true;
        const auto* w = instruction.words;
        for (uint16_t i = 0; i < instruction.num_operands; ++i) {
            const auto& operand = instruction.operands[i];
            if (operand.type != SPV_OPERAND_TYPE_ID || w[operand.offset] != perVertexBlock_)
                continue;
            if ((op == Op::OpAccessChain || op == Op::OpInBoundsAccessChain) &&
                operand.offset == 3 && instruction.num_words >= 5 && ConstantIs(w[4], positionMember_))
                continue;
            return Fail("only Position may be accessed in the vertex built-in output block");
        }
        return true;
    }

    Type TypeOf(uint32_t id) const {
        const auto it = types_.find(id);
        return it != types_.end() ? it->second : Type{};
    }

    const Decorations& DecorationsOf(uint32_t id) const {
        const auto it = decorations_.find(id);
        return it != decorations_.end() ? it->second : noDecorations_;
    }

    const Decorations& MemberDecorationsOf(uint32_t id, uint32_t index) const {
        const auto it = memberDecorations_.find(MemberKey(id, index));
        return it != memberDecorations_.end() ? it->second : noDecorations_;
    }

    bool IsFloat(uint32_t id) const {
        const auto type = TypeOf(id);
        return type.op == Op::OpTypeFloat && type.extent == 32;
    }

    bool IsFloatVector(uint32_t id, uint32_t size) const {
        const auto type = TypeOf(id);
        return type.op == Op::OpTypeVector && type.extent == size && IsFloat(type.element);
    }

    bool IsArray(Type type, uint32_t size) const {
        return type.op == Op::OpTypeArray && ConstantIs(type.extent, size);
    }

    bool ConstantIs(uint32_t id, uint32_t value) const {
        const auto it = constants_.find(id);
        return it != constants_.end() && it->second == value;
    }

    Stage stage_;
    const char* error_ = nullptr;
    uint32_t entryPoint_ = 0;
    uint32_t perVertexBlock_ = 0;
    uint32_t positionMember_ = 0;
    bool positionInput_ = false;
    bool positionOutput_ = false;
    bool meshUv_ = false;
    bool varyingUv_ = false;
    bool colorOutput_ = false;
    bool pushConstant_ = false;
    uint32_t textureBindings_ = 0;
    Decorations noDecorations_;
    // Sparse IDs: never size storage from the untrusted SPIR-V ID bound.
    std::unordered_set<uint32_t> entryInterface_;
    std::vector<Variable> variables_;
    std::unordered_map<uint32_t, Type> types_;
    std::unordered_map<uint32_t, uint32_t> constants_;
    std::unordered_map<uint32_t, std::vector<uint32_t>> structs_;
    std::unordered_map<uint32_t, Decorations> decorations_;
    std::unordered_map<uint64_t, Decorations> memberDecorations_;
};

std::string ValidateSpirv(spv_const_context context, const std::vector<uint32_t>& words) {
    // SPIRV-Tools accepts byte-swapped input; Vulkan consumes these same words
    // without conversion and requires host byte order.
    if (!words.empty() && words.front() != spv::MagicNumber)
        return "SPIR-V validation failed: invalid magic number or non-native byte order";
    spv_diagnostic raw = nullptr;
    const auto result = spvValidateBinary(context, words.data(), words.size(), &raw);
    const std::unique_ptr<spv_diagnostic_t, decltype(&spvDiagnosticDestroy)> diagnostic(raw, spvDiagnosticDestroy);
    if (result == SPV_SUCCESS)
        return {};
    return std::string("SPIR-V validation failed: ") +
           (diagnostic && diagnostic->error ? diagnostic->error : "invalid Vulkan 1.3 shader module");
}

} // namespace

std::string ValidateProjectGraphics(const std::vector<uint32_t>& vertex,
                                    const std::vector<uint32_t>& fragment,
                                    ProjectGraphicsInterface* interface) {
    const std::unique_ptr<spv_context_t, decltype(&spvContextDestroy)> context(
        spvContextCreate(SPV_ENV_VULKAN_1_3), spvContextDestroy);
    if (!context)
        return "SPIR-V validation could not create the Vulkan 1.3 context";
    if (const auto error = ValidateSpirv(context.get(), vertex); !error.empty())
        return "vertex: " + error;
    if (const auto error = ValidateSpirv(context.get(), fragment); !error.empty())
        return "fragment: " + error;

    ModuleInterface vertexInterface(Stage::Vertex);
    ModuleInterface fragmentInterface(Stage::Fragment);
    if (const auto error = vertexInterface.Reflect(context.get(), vertex); !error.empty())
        return "vertex: " + error;
    if (const auto error = fragmentInterface.Reflect(context.get(), fragment); !error.empty())
        return "fragment: " + error;
    if (vertexInterface.HasVaryingUv() != fragmentInterface.HasVaryingUv())
        return "Project Graphics ABI v1: vertex output and fragment input must match at varying location 0";
    if (interface) {
        interface->usesUV = vertexInterface.HasMeshUv();
        interface->textureBindings = vertexInterface.TextureBindings() | fragmentInterface.TextureBindings();
    }
    return {};
}

} // namespace Crescendo
