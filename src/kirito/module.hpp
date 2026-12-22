#ifndef KIRITO_MODULE_HPP
#define KIRITO_MODULE_HPP

#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

#include "fum/unordered_map.hpp"
#include "object.hpp"

namespace kirito {

// The C++-only state of a native module (regex's compiled-pattern cache, tensor's grad mode). It lives on the
// module object but outside `members`: a member can be rebound from Kirito, and the C++ that reads it back
// would then treat a String or an Integer as the state (a crash; audit H1). It must hold no Handle, since
// the collector does not trace it.
struct NativeModuleState {
    virtual ~NativeModuleState() = default;
};

// A module value: a namespace of named members (functions, values, types) reached by member
// access, e.g. io.print. Built by a NativeModule's setup() (its members live in `members`, which only C++
// changes: setMember, or a function of the module such as io.setstdout) or by running Kirito source (a .ki
// file or a frozen module, see makeLive): then its members ARE the module's top-level variables, read live
// from its scope, so a module function that rebinds one is seen through `m.x`. Either way Kirito code changes a
// module only through its functions: `m.x = v` throws.
class ModuleValue : public Object {
public:
    explicit ModuleValue(std::string name) : name_(std::move(name)) {}

    fum::unordered_map<std::string, Handle> members;   // a native module's members (empty for a live one)

    ValueKind kind() const override { return ValueKind::Module; }
    std::string typeName() const override { return "Module"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<module " + name_ + ">"; }
    bool equals(const ObjectArena&, const Object& other) const override { return this == &other; }
    void children(std::vector<Handle>& out) const override {
        for (const auto& [k, h] : members) out.push_back(h);
        if (isLive()) out.push_back(scope_);
    }
    // Make this the module of Kirito source whose top-level variables are `scope` (an EnvValue); `slots` maps
    // each exported name to its fixed index there (module slots are pre-declared, so indices never move).
    void makeLive(Handle scope, fum::unordered_map<std::string, uint32_t> slots) {
        scope_ = scope;
        slots_ = std::move(slots);
    }
    bool isLive() const { return scope_.generation != 0; }
    // The member `name`, or nullptr when there is none (a live module's variable whose `var` never ran has
    // none either).
    std::optional<Handle> member(KiritoVM& vm, const std::string& name) const;   // runtime.hpp
    // Every member, as name -> value.
    std::vector<std::pair<std::string, Handle>> memberList(KiritoVM& vm) const;  // runtime.hpp
    Handle getAttr(KiritoVM& vm, Handle, std::string_view name) override;                    // runtime.hpp
    // Assigning a member from Kirito throws, for every module.
    void setAttr(KiritoVM& vm, std::string_view name, Handle value) override;  // runtime.hpp
    // Barriered member install (the native ModuleBuilder path). A module is a per-VM singleton that
    // outlives every value bound into it, so once promoted it is a permanent old->young store site.
    void setMember(ObjectArena& arena, const std::string& name, Handle h) {
        gcWriteBarrier(arena, this, h);
        members[name] = h;
    }
    const std::string& name() const { return name_; }
    std::unique_ptr<NativeModuleState> nativeState;

private:
    std::string name_;
    Handle scope_{};                                    // a live module's scope, else none
    fum::unordered_map<std::string, uint32_t> slots_;   // a live module's exported names -> scope index
};

}  // namespace kirito

#endif
