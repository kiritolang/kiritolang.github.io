// C++ because what is tested is the embedding API: a NativeModule installed with install<T>() and a
// NativeClass constructor registered with registerGlobal, each then driven from Kirito. The language side
// of modules (import caching, unknown modules, the type conversions, reading stdin) is the golden
// tests/scripts/import_is_cached_and_conversions_read_input.ki.
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

static std::string evalStr(KiritoVM& vm, const std::string& src) {
    return vm.stringify(vm.runSource(src));
}

// A C++-authored module, registered exactly as a third party would.
struct MathMod : NativeModule {
    std::string name() const override { return "math2"; }
    void setup(ModuleBuilder& m) override {
        m.fn("square", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            int64_t n = static_cast<const IntVal&>(vm.arena().deref(a[0])).value();
            return vm.makeInt(n * n);
        });
    }
};

// A C++-authored object type, exposed via a registered constructor.
struct Point : NativeClass<Point> {
    static constexpr const char* kTypeName = "Point";
    int64_t x, y;
    Point(int64_t px, int64_t py) : x(px), y(py) {}
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "x") return vm.makeInt(x);
        if (name == "y") return vm.makeInt(y);
        return Object::getAttr(vm, self, name);
    }
};

int main() {
    // extension: a C++ NativeModule, driven from Kirito
    {
        KiritoVM vm;
        vm.install<MathMod>();
        CHECK(evalStr(vm, "import(\"math2\").square(6)") == "36");
    }

    // extension: a C++ NativeClass with a registered constructor, driven from Kirito
    {
        KiritoVM vm;
        vm.registerGlobal("Point", vm.arena().alloc(std::make_unique<NativeFunction>(
            "Point", [](KiritoVM& kv, std::span<const Handle> a) -> Handle {
                int64_t x = static_cast<const IntVal&>(kv.arena().deref(a[0])).value();
                int64_t y = static_cast<const IntVal&>(kv.arena().deref(a[1])).value();
                return kv.arena().alloc(std::make_unique<Point>(x, y));
            })));
        CHECK(evalStr(vm, "var p = Point(3, 4)\np.x + p.y") == "7");
    }

    return RUN_TESTS();
}
