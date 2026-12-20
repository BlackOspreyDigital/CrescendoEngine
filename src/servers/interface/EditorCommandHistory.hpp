#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace Crescendo {

class EditorCommandHistory {
public:
    enum class Direction { Undo, Redo };
    using Apply = std::function<bool(Direction)>;

    bool CanUndo() const { return cursor != 0; }
    bool CanRedo() const { return cursor != commands.size(); }

    // Record only after a successful edit. Replay callbacks apply directly, without
    // recording, and must leave the edited state unchanged when returning false.
    void RecordApplied(const void* target, Apply apply, std::vector<const void*> related = {}) {
        commands.erase(commands.begin() + cursor, commands.end());
        if (commands.size() == capacity) commands.erase(commands.begin());
        commands.push_back({target, std::move(apply), std::move(related)});
        cursor = commands.size();
    }

    bool Undo() {
        if (!CanUndo() || !commands[cursor - 1].apply(Direction::Undo)) return false;
        --cursor;
        return true;
    }

    bool Redo() {
        if (!CanRedo() || !commands[cursor].apply(Direction::Redo)) return false;
        ++cursor;
        return true;
    }

    void ForgetTarget(const void* target) {
        const auto matches = [target](const Command& command) {
            return command.target == target || std::find(command.related.begin(), command.related.end(), target) != command.related.end();
        };
        const auto split = commands.begin() + cursor;
        const auto appliedEnd = std::remove_if(commands.begin(), split, matches);
        cursor = static_cast<std::size_t>(appliedEnd - commands.begin());
        commands.erase(appliedEnd, split);
        commands.erase(std::remove_if(commands.begin() + cursor, commands.end(), matches), commands.end());
    }

    void Clear() {
        commands.clear();
        cursor = 0;
    }

private:
    struct Command {
        const void* target;
        Apply apply;
        std::vector<const void*> related;
    };

    static constexpr std::size_t capacity = 128;
    std::vector<Command> commands;
    std::size_t cursor = 0;
};

}
