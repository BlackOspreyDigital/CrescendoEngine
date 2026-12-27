#include "servers/rendering/ProjectShaderValidation.hpp"

#include <spirv-tools/libspirv.hpp>

#include <iostream>
#include <string>
#include <string_view>

namespace {

constexpr char Vertex[] = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Vertex %main "main" %localPosition %localUv %varyingUv %vertex %draw
OpDecorate %localPosition Location 0
OpDecorate %localUv Location 3
OpDecorate %varyingUv Location 0
OpDecorate %PerVertex Block
OpMemberDecorate %PerVertex 0 BuiltIn Position
OpMemberDecorate %PerVertex 1 BuiltIn PointSize
OpMemberDecorate %PerVertex 2 BuiltIn ClipDistance
OpMemberDecorate %PerVertex 3 BuiltIn CullDistance
OpDecorate %ProjectDraw Block
OpMemberDecorate %ProjectDraw 0 ColMajor
OpMemberDecorate %ProjectDraw 0 Offset 0
OpMemberDecorate %ProjectDraw 0 MatrixStride 16
OpMemberDecorate %ProjectDraw 1 Offset 64
OpDecorate %params ArrayStride 16
%void = OpTypeVoid
%function = OpTypeFunction %void
%float = OpTypeFloat 32
%vec2 = OpTypeVector %float 2
%vec3 = OpTypeVector %float 3
%vec4 = OpTypeVector %float 4
%uint = OpTypeInt 32 0
%uvec4 = OpTypeVector %uint 4
%one = OpConstant %uint 1
%four = OpConstant %uint 4
%zero = OpConstant %uint 0
%oneFloat = OpConstant %float 1
%mat4 = OpTypeMatrix %vec4 4
%distances = OpTypeArray %float %one
%params = OpTypeArray %uvec4 %four
%PerVertex = OpTypeStruct %vec4 %float %distances %distances
%ProjectDraw = OpTypeStruct %mat4 %params
%inVec3 = OpTypePointer Input %vec3
%inVec2 = OpTypePointer Input %vec2
%outVec2 = OpTypePointer Output %vec2
%outVec4 = OpTypePointer Output %vec4
%outFloat = OpTypePointer Output %float
%outVertex = OpTypePointer Output %PerVertex
%drawPtr = OpTypePointer PushConstant %ProjectDraw
%matPtr = OpTypePointer PushConstant %mat4
%localPosition = OpVariable %inVec3 Input
%localUv = OpVariable %inVec2 Input
%varyingUv = OpVariable %outVec2 Output
%vertex = OpVariable %outVertex Output
%draw = OpVariable %drawPtr PushConstant
%main = OpFunction %void None %function
%entry = OpLabel
%position = OpLoad %vec3 %localPosition
%local = OpCompositeConstruct %vec4 %position %oneFloat
%clipPtr = OpAccessChain %matPtr %draw %zero
%clip = OpLoad %mat4 %clipPtr
%projected = OpMatrixTimesVector %vec4 %clip %local
%outPosition = OpAccessChain %outVec4 %vertex %zero
OpStore %outPosition %projected
%uv = OpLoad %vec2 %localUv
OpStore %varyingUv %uv
OpReturn
OpFunctionEnd
)";

constexpr char Fragment[] = R"(
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %varyingUv %color
OpExecutionMode %main OriginUpperLeft
OpDecorate %varyingUv Location 0
OpDecorate %color Location 0
%void = OpTypeVoid
%function = OpTypeFunction %void
%float = OpTypeFloat 32
%vec2 = OpTypeVector %float 2
%vec4 = OpTypeVector %float 4
%zero = OpConstant %float 0
%one = OpConstant %float 1
%inVec2 = OpTypePointer Input %vec2
%outVec4 = OpTypePointer Output %vec4
%varyingUv = OpVariable %inVec2 Input
%color = OpVariable %outVec4 Output
%main = OpFunction %void None %function
%entry = OpLabel
%uv = OpLoad %vec2 %varyingUv
%rgba = OpCompositeConstruct %vec4 %uv %zero %one
OpStore %color %rgba
OpReturn
OpFunctionEnd
)";

int failures = 0;

void Expect(bool ok, const char* name, const std::string& diagnostic = {}) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << name;
        if (!diagnostic.empty())
            std::cerr << ": " << diagnostic;
        std::cerr << '\n';
    }
}

std::string Replace(std::string text, std::string_view from, std::string_view to = {}) {
    const auto start = text.find(from);
    Expect(start != std::string::npos, "fixture replacement found", std::string(from));
    if (start != std::string::npos)
        text.replace(start, from.size(), to);
    return text;
}

void ExpectAbiFailure(const std::vector<uint32_t>& vertex, const std::vector<uint32_t>& fragment,
                      const char* name, std::string_view expected) {
    const auto error = Crescendo::ValidateProjectGraphics(vertex, fragment);
    Expect(error.find("Project Graphics ABI v1") != std::string::npos &&
           error.find(expected) != std::string::npos, name, error);
}

} // namespace

int main() {
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_3);
    std::string assemblyError;
    tools.SetMessageConsumer([&](spv_message_level_t, const char*, const spv_position_t&, const char* message) {
        assemblyError = message;
    });
    const auto assemble = [&](const std::string& source) {
        assemblyError.clear();
        std::vector<uint32_t> words;
        if (!tools.Assemble(source, &words))
            Expect(false, "assemble fixture", assemblyError);
        return words;
    };

    const auto vertex = assemble(Vertex);
    const auto fragment = assemble(Fragment);
    Crescendo::ProjectGraphicsInterface interface;
    auto error = Crescendo::ValidateProjectGraphics(vertex, fragment, &interface);
    Expect(error.empty() && interface.usesUV && interface.textureBindings == 0,
           "matching UV interfaces and inactive gl_PerVertex built-ins", error);

    auto noUvVertex = Replace(Vertex, " %localUv %varyingUv");
    noUvVertex = Replace(noUvVertex, "OpDecorate %localUv Location 3\nOpDecorate %varyingUv Location 0\n");
    noUvVertex = Replace(noUvVertex, "%localUv = OpVariable %inVec2 Input\n%varyingUv = OpVariable %outVec2 Output\n");
    noUvVertex = Replace(noUvVertex, "%uv = OpLoad %vec2 %localUv\nOpStore %varyingUv %uv\n");
    auto noUvFragment = Replace(Fragment, " %varyingUv %color", " %color");
    noUvFragment = Replace(noUvFragment, "OpDecorate %varyingUv Location 0\n");
    noUvFragment = Replace(noUvFragment, "%varyingUv = OpVariable %inVec2 Input\n");
    noUvFragment = Replace(noUvFragment, "%uv = OpLoad %vec2 %varyingUv\n%rgba = OpCompositeConstruct %vec4 %uv %zero %one\n",
                           "%rgba = OpCompositeConstruct %vec4 %zero %zero %zero %one\n");
    const auto vertexWithoutUv = assemble(noUvVertex);
    const auto fragmentWithoutUv = assemble(noUvFragment);
    interface = {};
    interface.usesUV = true;
    error = Crescendo::ValidateProjectGraphics(vertexWithoutUv, fragmentWithoutUv, &interface);
    Expect(error.empty() && !interface.usesUV && interface.textureBindings == 0,
           "a shader pair without UV interfaces", error);
    ExpectAbiFailure(vertex, fragmentWithoutUv, "varying linkage is enforced", "varying location 0");
    ExpectAbiFailure(vertexWithoutUv, fragment, "unprovided fragment UV is rejected", "varying location 0");

    const auto wrongLayout = assemble(Replace(Vertex, "OpMemberDecorate %ProjectDraw 1 Offset 64",
                                              "OpMemberDecorate %ProjectDraw 1 Offset 80"));
    ExpectAbiFailure(wrongLayout, fragment, "an aligned but incompatible push-constant layout is rejected", "layout");
    ExpectAbiFailure(fragment, vertex, "valid modules cannot be used in the wrong stages", "requested stage");

    auto separateSampler = Replace(Fragment, " %varyingUv %color", " %varyingUv %color %sampler");
    separateSampler = Replace(separateSampler, "OpDecorate %color Location 0\n",
                              "OpDecorate %color Location 0\nOpDecorate %sampler DescriptorSet 0\nOpDecorate %sampler Binding 0\n");
    separateSampler = Replace(separateSampler, "%main = OpFunction",
                              "%samplerType = OpTypeSampler\n"
                              "%samplerPtr = OpTypePointer UniformConstant %samplerType\n"
                              "%sampler = OpVariable %samplerPtr UniformConstant\n%main = OpFunction");
    ExpectAbiFailure(vertex, assemble(separateSampler), "separate sampler objects are rejected", "descriptor");

    const auto makeTextured = [&](const char* dim, uint32_t set, uint32_t binding,
                                  std::string_view operation = {}) {
        std::string source = Replace(Fragment, " %varyingUv %color", " %varyingUv %color %sampler");
        source = Replace(source, "OpDecorate %color Location 0\n",
                         "OpDecorate %color Location 0\nOpDecorate %sampler DescriptorSet " +
                         std::to_string(set) + "\nOpDecorate %sampler Binding " + std::to_string(binding) + "\n");
        source = Replace(source, "%main = OpFunction",
                         std::string("%imageType = OpTypeImage %float ") + dim + " 0 0 0 1 Unknown\n"
                         "%sampledType = OpTypeSampledImage %imageType\n"
                         "%samplerPtr = OpTypePointer UniformConstant %sampledType\n"
                         "%sampler = OpVariable %samplerPtr UniformConstant\n%main = OpFunction");
        source = Replace(source, "%uv = OpLoad %vec2 %varyingUv\n",
                         "%uv = OpLoad %vec2 %varyingUv\n"
                         "%loaded = OpLoad %sampledType %sampler\n" + std::string(operation));
        return source;
    };
    const auto textured = assemble(makeTextured("2D", 0, 2,
        "%sample = OpImageSampleImplicitLod %vec4 %loaded %uv\n"));
    interface = {};
    error = Crescendo::ValidateProjectGraphics(vertex, textured, &interface);
    Expect(error.empty() && (interface.textureBindings == (1u << 2)),
           "combined sampler2D binding 2 is accepted and reflected", error);
    ExpectAbiFailure(vertex, assemble(makeTextured("2D", 1, 0)), "sampler descriptors require set 0", "descriptor set 0");
    ExpectAbiFailure(vertex, assemble(makeTextured("2D", 0, 4)), "sampler descriptor binding range is enforced", "binding");
    ExpectAbiFailure(vertex, assemble(makeTextured("Cube", 0, 0)), "sampler cube descriptors are rejected", "sampler2D");
    ExpectAbiFailure(vertex, assemble(makeTextured("3D", 0, 0)), "non-2D image descriptors are rejected", "sampler2D");

    const auto comparison = assemble(makeTextured("2D", 0, 2,
        "%sample = OpImageSampleDrefImplicitLod %float %loaded %uv %zero\n"));
    ExpectAbiFailure(vertex, comparison, "Dref is rejected even if the type declares a color image",
                     "depth comparison sampling");

    auto noColor = Replace(Fragment, " %varyingUv %color", " %varyingUv");
    noColor = Replace(noColor, "OpDecorate %color Location 0\n");
    noColor = Replace(noColor, "%color = OpVariable %outVec4 Output\n");
    noColor = Replace(noColor, "OpStore %color %rgba\n");
    ExpectAbiFailure(vertex, assemble(noColor), "fragment color declaration is required", "output at location 0");

    const auto pointSize = assemble(Replace(Vertex, "OpStore %outPosition %projected\n",
                                            "OpStore %outPosition %projected\n"
                                            "%size = OpAccessChain %outFloat %vertex %one\nOpStore %size %oneFloat\n"));
    ExpectAbiFailure(pointSize, fragment, "a default built-in may be declared but not accessed", "only Position");

    const auto optionalCapability = assemble(Replace(Vertex, "OpCapability Shader\n",
                                                      "OpCapability Shader\nOpCapability Float64\n"));
    ExpectAbiFailure(optionalCapability, fragment, "optional device capabilities are rejected", "Shader capability");

    const auto specialization = assemble(Replace(Fragment, "%one = OpConstant %float 1",
                                                  "%one = OpSpecConstant %float 1"));
    ExpectAbiFailure(vertex, specialization, "specialization without a SpecId is rejected", "specialization constants");

    auto swapped = fragment;
    for (auto& word : swapped)
        word = (word << 24) | ((word & 0x0000ff00u) << 8) | ((word & 0x00ff0000u) >> 8) | (word >> 24);
    error = Crescendo::ValidateProjectGraphics(vertex, swapped);
    Expect(error.find("fragment: SPIR-V validation failed") != std::string::npos &&
           error.find("byte order") != std::string::npos,
           "opposite-endian words must not reach Vulkan unconverted", error);

    auto malformed = fragment;
    if (!malformed.empty())
        malformed.pop_back(); // Omit OpFunctionEnd.
    error = Crescendo::ValidateProjectGraphics(vertex, malformed, nullptr);
    Expect(error.find("fragment: SPIR-V validation failed") != std::string::npos &&
           error.find("Project Graphics ABI v1") == std::string::npos,
           "malformed SPIR-V is diagnosed separately from ABI incompatibility", error);

    return failures == 0 ? 0 : 1;
}
