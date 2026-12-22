#ifndef KIRITO_STDLIB_SERDE_HPP
#define KIRITO_STDLIB_SERDE_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fum/unordered_map.hpp"
#include "builtins.hpp"
#include "bytes.hpp"
#include "class_value.hpp"
#include "collections.hpp"
#include "environment.hpp"
#include "function.hpp"
#include "locals.hpp"
#include "module.hpp"
#include "native.hpp"
#include "stdlib_io.hpp"   // FileVal, for saveBlob
#include "wide_compat.hpp"

namespace kirito {

// Shared object-graph (de)serialization core for the `serialize` (human-readable text) and `dump`
// (compact binary) modules. Both preserve shared references and cycles in exactly the same way —
// they differ ONLY in how the flat object table below is encoded to / decoded from bytes. The graph
// walk (identity ids, cycle termination, supported-type knowledge) and the two-pass reconstruction
// live here once; each module supplies just its byte format.
namespace serde {

// Format-neutral view of one serialized object: a kind tag, the scalar payload (only the field
// matching `tag` is meaningful), and — for containers — the ids of referenced objects (List/Set: the
// elements; Dict: key0, val0, key1, val1, …). Tag values are the binary wire tags too.
// Object: a user-class instance flattened by attributes — `s` is the class name, `links` are
//   key0,val0,key1,val1,… (keys are String ids). Reconstructed by looking the class up by name and
//   restoring the attributes.
// Stateful: an instance whose class defines `_getstate_`/`_setstate_` — `s` is the class/type name,
//   `links` is a single id pointing at the value `_getstate_` returned; on load the object is created
//   and `_setstate_(state)` is called. `native` marks a native type (BigInt, DateTime, ...), rebuilt by
//   its registered deserializer only, so a user class of the same name cannot stand in for it. It has
//   its own wire tag (dump 13, serialize 'Q'); a Stateful written without it (blobs from before the
//   flag) resolves a class first and a deserializer second, as those writers expected.
// Function: a Kirito function value, self-contained — `s` is its verbatim source text, `s2` the name it
//   is called by (its binding name, "" if anonymous; tracebacks and arity errors use it), `links` are
//   name/value id pairs (like a Dict) for its captured free variables (closure); re-parsed on load. `i`
//   is 0 (a function has no definition-time free variables — its body runs only when called).
// Bytes: `s` is the raw byte string. Its own kind rather than a Stateful with a String state, so the
//   binary codec stores the bytes as they are (a latin-1 String state costs two bytes per byte >= 0x80).
// Class: a Kirito class value — `s` is its verbatim `class ...:` source, `s2` its name, `links` the
//   captured free-variable name/value pairs (EAGER ones first), and `i` the eager count (free variables
//   the base/class-var initializers need at build time; the rest are lazy method references). Re-run on
//   load, which also re-registers the class so its instances deserialize.
// Module: a standard/user module — `s` is its import name; reconstructed by re-importing it (not by
//   value), so a serialized function that uses `math`/`json`/… reconnects to the loading VM's module.
enum class Tag : uint8_t {
    None = 0, Bool = 1, Integer = 2, Float = 3, String = 4, List = 5, Dict = 6, Set = 7,
    Object = 8, Stateful = 9, Function = 10, Class = 11, Module = 12,
    Bytes = 14   // 13 is dump's wire tag for a native Stateful
};

struct Node {
    Tag tag = Tag::None;
    bool b = false;
    int64_t i = 0;
    double f = 0.0;
    std::string s;
    std::string s2;   // Class: the class name; Function: the name it is called by (others leave it empty)
    std::vector<uint32_t> links;
    bool native = false;   // Stateful: a native type, not a user class
};

// The value of a free variable `name` looked up from `scope`, but ONLY when it is bound in a NON-global
// scope — a genuine closure capture that must travel with a serialized function/class. A name resolved
// in the global/builtin scope (or unbound) returns nullopt: the loading VM re-resolves it to its own
// builtin, so it need not be serialized. This is the "std reimport / user travels" boundary in action.
inline std::optional<Handle> closureCapture(KiritoVM& vm, Handle scope, const std::string& name) {
    Handle cur = scope;
    while (cur.slot) {
        if (cur == vm.global()) return std::nullopt;   // reached builtins -> not a captured variable
        const auto& e = static_cast<const EnvValue&>(vm.arena().deref(cur));
        if (const Handle* h = e.findLocal(name)) return *h;
        if (!e.hasParent()) return std::nullopt;
        cur = e.parent();
    }
    return std::nullopt;
}

// The bound method handle for `name` if `h`'s object defines it as a callable, else nullopt. Works
// for user instances (via the class chain) and native objects (which expose methods through getAttr).
inline std::optional<Handle> serdeMethod(KiritoVM& vm, Handle h, const char* name) {
    Object& o = vm.arena().deref(h);
    if (auto* inst = dynamic_cast<InstanceValue*>(&o))
        if (!inst->findMethod(vm.arena(), name)) return std::nullopt;
    try {
        Handle m = o.getAttr(vm, h, name);
        ValueKind k = vm.arena().deref(m).kind();
        if (k == ValueKind::Function || k == ValueKind::NativeFunction) return m;
    } catch (const KiritoError&) {
    }
    return std::nullopt;
}

// Flatten a Kirito function value into `n`: its verbatim source plus a snapshot of the free variables
// it captures (each recursively visited). Deliberately a SEPARATE function, not inline in `visit`'s
// switch below: its locals (a NameSet, vectors) would otherwise inflate the per-node stack frame of the
// recursive walk, so a deeply nested PLAIN-DATA graph would overflow the native stack before the depth
// guard could fire. Here they live only on the (rare) function-node frame.
inline void flattenFunction(KiritoVM& vm, KiFunction& fn, Node& n, RootScope& roots,
                            const std::function<uint32_t(Handle)>& visit, const char* verb) {
    if (fn.def().source.empty())
        throw KiritoError(std::string("cannot ") + verb + " this function: its source text was not "
            "captured (a function built through the C++ API without its source)");
    n.tag = Tag::Function;
    n.s = fn.def().source;
    n.s2 = fn.name();
    n.i = 0;  // a function has no definition-time (eager) free variables
    NameSet fvSet = freeVariables(fn.def());
    std::vector<std::string> names(fvSet.begin(), fvSet.end());
    std::sort(names.begin(), names.end());   // deterministic output
    for (const auto& fv : names) {
        auto val = closureCapture(vm, fn.closure(), fv);
        if (!val) continue;                  // a builtin/global — re-resolved on load
        roots.add(*val);
        n.links.push_back(visit(roots.add(vm.makeString(fv))));
        n.links.push_back(visit(*val));
    }
}

// Flatten a Kirito class value into `n`: its source, name, and free-variable snapshot with the EAGER
// ones (base + class-variable initializers) first and `n.i` counting them. Separate from `visit` for
// the same stack-frame reason as flattenFunction.
inline void flattenClass(KiritoVM& vm, ClassValue& cls, Node& n, RootScope& roots,
                         const std::function<uint32_t(Handle)>& visit, const char* verb) {
    if (!cls.def || cls.def->source.empty())
        throw KiritoError(std::string("cannot ") + verb + " class '" + cls.name +
                          "': its source text was not captured");
    n.tag = Tag::Class;
    n.s = cls.def->source;
    n.s2 = cls.name;
    NameSet allSet = freeVariables(*cls.def);
    NameSet eagerSet = eagerFreeVariables(*cls.def);
    std::vector<std::string> eager, lazy;
    for (const auto& fv : allSet) (eagerSet.count(fv) ? eager : lazy).push_back(fv);
    std::sort(eager.begin(), eager.end());
    std::sort(lazy.begin(), lazy.end());
    auto capture = [&](const std::vector<std::string>& names) {
        for (const auto& fv : names) {
            auto val = closureCapture(vm, cls.closure, fv);
            if (!val) continue;
            roots.add(*val);
            n.links.push_back(visit(roots.add(vm.makeString(fv))));
            n.links.push_back(visit(*val));
        }
    };
    capture(eager);
    n.i = static_cast<int64_t>(n.links.size() / 2);
    capture(lazy);
}

// Walk the graph rooted at `root`, giving every reachable object an id by identity (a value reachable
// by two paths is recorded once; an id is reserved before recursing so cycles terminate) and flatten
// it into a Node table. `verb` ("serialize" / "dump") names the operation in error messages. Returns
// the table and the root's id. Supported kinds: None/Bool/Integer/Float/String/Bytes/List/Dict/Set,
// user `class` instances (by attributes, or via the _getstate_/_setstate_ protocol), serializable
// native value types (Matrix/Complex/Tensor/DateTime/Random), and Function/Class/Module values.
inline std::pair<std::vector<Node>, uint32_t> flatten(KiritoVM& vm, Handle root, const char* verb) {
    fum::unordered_map<const Object*, uint32_t> ids;
    std::vector<Node> nodes;
    // A _getstate_ may change any object of the graph, so each container is walked as a snapshot, and
    // everything reached stays rooted: an `ids` address must not be reused by a new object.
    RootScope roots(vm);
    roots.add(root);
    int depth = 0;
    std::function<uint32_t(Handle)> visit = [&](Handle h) -> uint32_t {
        const Object* op = &vm.arena().deref(h);
        auto found = ids.find(op);
        if (found != ids.end()) return found->second;
        // Ids are 32-bit in both formats (and UINT32_MAX marks a bad id on load), so a graph that would
        // need more is refused rather than given ids that wrap onto other values.
        if (nodes.size() >= UINT32_MAX)
            throw KiritoError(std::string("cannot ") + verb + ": more than " + std::to_string(UINT32_MAX - 1) + " values");
        uint32_t id = static_cast<uint32_t>(nodes.size());
        ids[op] = id;
        nodes.emplace_back();   // reserve the slot first, so a reference back here (a cycle) resolves
        // Guard against overflowing the native stack on a pathologically deep graph — the walk must
        // THROW well before the recursion exhausts the ~8 MB stack. The ceiling is a frame-count proxy
        // for stack usage, so it carries margin below the measured overflow point (~9700 frames in a
        // debug build); real data never nests thousands deep (JSON parsers cap near 1000). ASan enlarges
        // every frame, so the walk overflows far sooner there — use a much smaller ceiling.
#if defined(KIRITO_SANITIZER_BUILD)
        constexpr int kMaxFlattenDepth = 1500;
#else
        constexpr int kMaxFlattenDepth = 8000;
#endif
        if (++depth > kMaxFlattenDepth)
            throw KiritoError(std::string("structure too deeply nested to ") + verb);
        Node n;
        Object& o = vm.arena().deref(h);
        switch (o.kind()) {
            case ValueKind::None: { n.tag = Tag::None; } break;
            case ValueKind::Bool: { n.tag = Tag::Bool; n.b = static_cast<BoolVal&>(o).value(); } break;
            case ValueKind::Integer: { n.tag = Tag::Integer; n.i = static_cast<IntVal&>(o).value(); } break;
            case ValueKind::Float: { n.tag = Tag::Float; n.f = static_cast<FloatVal&>(o).value(); } break;
            case ValueKind::String: { n.tag = Tag::String; n.s = static_cast<StrVal&>(o).value(); } break;
            case ValueKind::List:
            case ValueKind::Dict:
            case ValueKind::Set: {
                n.tag = o.kind() == ValueKind::List ? Tag::List : o.kind() == ValueKind::Dict ? Tag::Dict : Tag::Set;
                std::vector<Handle> members;
                o.children(members);             // a Dict gives key0, val0, key1, ... — the order of `links`
                roots.addAll(members);
                for (Handle m : members) n.links.push_back(visit(m));
            } break;
            case ValueKind::Instance: {
                if (o.isBytesValue()) {
                    n.tag = Tag::Bytes;
                    n.s = static_cast<BytesVal&>(o).data;
                    break;
                }
                InstanceValue* inst = dynamic_cast<InstanceValue*>(&o);
                // A USER-class instance pulls its CLASS into the graph too (as a Class node), so the
                // whole thing round-trips self-contained — a fresh VM rebuilds the class from the blob
                // and the instance below reconnects to it, needing no import. A NATIVE type that opts in
                // via _getstate_ (Matrix/DateTime/…) reconnects through its registered factory instead,
                // so its "class" does not travel. The class id is discarded: reachability alone puts the
                // Class node in the table, where rebuild's class pass materialises + re-registers it.
                if (inst) visit(inst->cls);
                // A `_getstate_` override (user class OR a native type that opts in) wins: serialize
                // whatever it returns, tagged with the type name so `_setstate_` can restore it.
                // Without _setstate_ the value could be written but never read back, and save would replace a
                // good file with that one: refused here, before anything is written. (Checked before the
                // _getstate_ method is fetched: that bound method is unrooted, and these lookups allocate.) A native type
                // shows its methods only through getAttr, so its _getstate_ is looked up the same way.
                const bool hasGetstate = inst ? inst->findMethod(vm.arena(), "_getstate_") != nullptr
                                              : serdeMethod(vm, h, "_getstate_").has_value();
                if (hasGetstate && !serdeMethod(vm, h, "_setstate_"))
                    throw KiritoError("cannot serialize '" + (inst ? inst->className : o.typeName()) +
                                      "': it defines _getstate_ but no _setstate_");
                if (auto gs = serdeMethod(vm, h, "_getstate_")) {
                    Handle state = roots.add(vm.arena().deref(*gs).call(vm, {}));
                    n.tag = Tag::Stateful;
                    n.native = inst == nullptr;
                    n.s = o.serialTypeName();
                    n.links.push_back(visit(state));
                    break;
                }
                // The mirror case: a class defining _setstate_ but NOT _getstate_ would fall through to
                // auto-serializing its attributes and _setstate_ would never run on load — silently
                // half-initializing any derived state.
                if (inst && serdeMethod(vm, h, "_setstate_"))
                    throw KiritoError("cannot serialize '" + inst->className +
                                      "': it defines _setstate_ but no _getstate_");
                // Otherwise a plain user-class instance auto-serializes its attributes.
                if (inst) {
                    n.tag = Tag::Object;
                    n.s = inst->className;
                    std::vector<Handle> members;
                    for (const auto& [k, v] : inst->attrs) {
                        members.push_back(roots.add(vm.makeString(k)));
                        members.push_back(roots.add(v));
                    }
                    for (Handle m : members) n.links.push_back(visit(m));
                    break;
                }
                throw KiritoError(std::string("cannot ") + verb + " type '" + o.typeName() +
                                  "' (define _getstate_/_setstate_ to make it serializable)");
            } break;
            case ValueKind::Module: {
                // A module reconnects by NAME on load (re-imported into the loading VM), not by value —
                // so a serialized closure over `math`/`json`/a user `.ki` module stays a live module.
                n.tag = Tag::Module;
                n.s = static_cast<ModuleValue&>(o).name();
            } break;
            case ValueKind::Function: {
                // Store the function's source + captured free variables (referenced helpers travel too;
                // builtins/modules are handled by closureCapture/the Module case). Kept in a helper so
                // its locals don't bloat this recursive frame — see flattenFunction.
                flattenFunction(vm, static_cast<KiFunction&>(o), n, roots, visit, verb);
            } break;
            case ValueKind::Class: {
                // Store the class's source + free-variable snapshot; re-running it on load also
                // re-registers the class, so its instances deserialize with no import. See flattenClass.
                flattenClass(vm, static_cast<ClassValue&>(o), n, roots, visit, verb);
            } break;
            case ValueKind::NativeFunction: {
                throw KiritoError(std::string("cannot ") + verb + " a native/built-in function '" +
                    static_cast<NativeFunction&>(o).name() +
                    "' (only Kirito-defined functions are serializable; a module reconnects by import)");
            } break;
            default: {
                throw KiritoError(std::string("cannot ") + verb + " type '" + o.typeName() + "'");
            } break;
        }
        --depth;
        nodes[id] = std::move(n);
        return id;
    };
    uint32_t rootId = visit(root);
    return {std::move(nodes), rootId};
}

// Rebuild the graph from a Node table in dependency order — leaves + modules, then function shells,
// then classes (which re-run their `class ...:` source, so a base class and class-variable initializers
// must already exist), then containers + instances — after which container links and instance attributes
// are wired, each function/class has its captured free variables bound into its scope (deferred so closure
// cycles and cross-references resolve), and finally every `_setstate_` runs, members before owners. Shared
// references and cycles are preserved throughout; the root id and every link id are bounds-checked.
inline Handle rebuild(KiritoVM& vm, const std::vector<Node>& nodes, uint32_t rootId) {
    uint32_t n = static_cast<uint32_t>(nodes.size());
    if (rootId >= n) throw KiritoError("serialized root id out of range");
    RootScope roots(vm);
    std::vector<Handle> objs(n);
    std::vector<Handle> deserScope(n);   // a Function/Class node -> the scope holding its free variables
    auto checkId = [&](uint32_t id) -> uint32_t {
        if (id >= n) throw KiritoError("serialized child id out of range");
        return id;
    };
    auto nameOf = [&](uint32_t id) -> const std::string& {
        const Node& name = nodes[checkId(id)];   // the node: its object may not be built yet
        if (name.tag != Tag::String)
            throw KiritoError("cannot deserialize: a free-variable name is not a String");
        return name.s;
    };
    // Bind a function/class node's captured free-variable NAMES into `env`: eager ones to their real
    // value (only when `eagerReal` — a class build needs its base/class-var refs now), the rest to a
    // None placeholder overwritten in the final wiring pass. The names must be present up front so the
    // re-parse's name resolution succeeds and each reference addresses the right slot.
    auto declareFreeVars = [&](EnvValue& env, const Node& nd, bool eagerReal) {
        std::size_t pairs = nd.links.size() / 2;
        std::size_t eagerCount = static_cast<std::size_t>(nd.i);
        for (std::size_t k = 0; k < pairs; ++k) {
            bool eager = k < eagerCount;
            Handle val = (eagerReal && eager) ? objs[checkId(nd.links[2 * k + 1])] : vm.none();
            env.define(vm.arena(), nameOf(nd.links[2 * k]), val);
        }
    };

    // Allocate the empty SHELL for a container / user instance / native stateful node — its contents,
    // attributes and state are wired by the later passes; the shell just gives the id a live identity.
    // Idempotent (skips a node already built): shared by pass 1 (all non-early nodes) AND pass 0c, which
    // pre-shells the instances/statefuls/containers an eager class-variable initializer captures BY
    // HANDLE (e.g. `class Holder: var ref = someInstance`) so the class body can bind them before pass 1
    // runs. A user instance still needs its class resolvable now — pass 0c only pre-shells one once
    // frontierDepsReady confirms the class is built.
    auto allocShell = [&](uint32_t i) {
        if (objs[i].slot) return;   // already built/allocated
        const Node& nd = nodes[i];
        switch (nd.tag) {
            case Tag::List: { objs[i] = roots.add(vm.alloc(std::make_unique<ListVal>())); } break;
            case Tag::Dict: { objs[i] = roots.add(vm.alloc(std::make_unique<DictVal>())); } break;
            case Tag::Set:  { objs[i] = roots.add(vm.alloc(std::make_unique<SetVal>()));  } break;
            case Tag::Object:
            case Tag::Stateful: {
                // A user instance's class name may be qualified `module:Class`; resolve fuzzily so it
                // reconstructs to the right module's class (or falls back to a same-named class).
                const Handle* cls = nd.native ? nullptr : vm.findClassFuzzy(nd.s);
                if (cls && vm.arena().deref(*cls).kind() == ValueKind::Class) {
                    // a user class: create a bare instance now; attributes/state are filled below
                    auto inst = std::make_unique<InstanceValue>();
                    inst->cls = *cls;
                    // Mirror the RESOLVED class's identity name, not the blob's stored name: when the
                    // exact qualified class is absent and findClassFuzzy binds a same-named class from
                    // another module (or a bare re-parse), className must agree with inst->cls so
                    // type()/str() and isinstance (which walks inst->cls) can never disagree.
                    inst->className = static_cast<const ClassValue&>(vm.arena().deref(*cls)).name;
                    inst->ownerVM_ = &vm;   // owner VM for _hash_/_eq_/_bool_ (multi-VM safe)
                    // Cache the dunder availability now — single-sourced with ClassValue::callFull via
                    // cacheDunderFlags — so a deserialised instance is hashable/equatable/truthy to the
                    // SAME extent as a freshly constructed one (previously _bool_ was dropped here,
                    // silently making a restored falsy instance truthy — A08 F08-2).
                    const auto& cv = static_cast<const ClassValue&>(vm.arena().deref(*cls));
                    inst->cacheDunderFlags(cv, vm.arena());
                    Handle ih = roots.add(vm.alloc(std::move(inst)));
                    static_cast<InstanceValue&>(vm.arena().deref(ih)).selfHandle = ih;
                    objs[i] = ih;
                } else if (nd.tag == Tag::Stateful) {
                    // a native type that opted in: its registered factory builds an empty object now
                    // (so cycles/shared refs resolve); _setstate_ fills it in pass 3.
                    const auto* factory = vm.findDeserializer(nd.s);
                    if (!factory)
                        throw KiritoError("cannot deserialize '" + nd.s +
                                          "': no class or registered deserializer in this VM");
                    objs[i] = roots.add((*factory)(vm, vm.none()));
                } else {
                    throw KiritoError("cannot deserialize: class '" + nd.s + "' is not defined in this VM");
                }
            } break;
            default: break;  // leaves/modules/functions/classes are built by other passes
        }
    };

    // Pass 0a: leaf values (valued) + modules (re-imported by name). A function/class rebuild may need
    // these already present — a captured scalar, the String nodes naming its free variables, a module.
    for (uint32_t i = 0; i < n; ++i) {
        const Node& nd = nodes[i];
        switch (nd.tag) {
            case Tag::None: { objs[i] = vm.none(); } break;
            case Tag::Bool: { objs[i] = vm.makeBool(nd.b); } break;
            case Tag::Integer: { objs[i] = roots.add(vm.makeInt(nd.i)); } break;
            case Tag::Float: { objs[i] = roots.add(vm.makeFloat(nd.f)); } break;
            case Tag::String: {
                objs[i] = roots.add(detail::makeKnownString(vm, outsideText(nd.s, "a String in the serialized data", 0)));
            } break;
            case Tag::Bytes: { objs[i] = roots.add(vm.alloc(std::make_unique<BytesVal>(nd.s))); } break;
            case Tag::Module: { objs[i] = roots.add(vm.importModule(nd.s)); } break;
            default: break;  // containers/instances/stateful/function/class -> later passes
        }
    }
    // A class's eager class-variable initializers RUN during its rebuild (pass 0c), so everything they
    // can reach must be real by then — including through a captured helper's own free variables and
    // through a captured container. `earlyBuilt` marks the nodes that exist before pass 0c: leaves,
    // modules, function shells, and containers holding only such nodes. A class, instance or native
    // stateful is excluded — those are built in pass 0c/1/3 — and a container transitively holding one
    // is demoted below, so it keeps its original (pass 1/2) build.
    std::vector<char> earlyBuilt(n, 1);
    {
        std::vector<std::vector<uint32_t>> holders(n);   // node -> the containers it is a member of
        std::vector<uint32_t> late;                      // nodes whose holders are still to be demoted
        for (uint32_t i = 0; i < n; ++i) {
            switch (nodes[i].tag) {
                case Tag::List: case Tag::Set: case Tag::Dict: {
                    for (uint32_t m : nodes[i].links) holders[checkId(m)].push_back(i);
                } break;
                case Tag::Object: case Tag::Stateful: case Tag::Class: {
                    earlyBuilt[i] = 0;
                    late.push_back(i);
                } break;
                default: break;
            }
        }
        while (!late.empty()) {                          // each node is demoted once: linear in the links
            uint32_t m = late.back();
            late.pop_back();
            for (uint32_t i : holders[m])
                if (std::exchange(earlyBuilt[i], char{0})) late.push_back(i);
        }
    }
    // Pass 0b: function shells — re-parse each function's source in a fresh scope whose free variables
    // are pre-declared as placeholders. A body never runs at definition, so real values can wait for the
    // final wiring pass; this is also what lets closure cycles (e.g. self-recursion) reconstruct.
    for (uint32_t i = 0; i < n; ++i) {
        if (nodes[i].tag != Tag::Function) continue;
        const Node& nd = nodes[i];
        Handle S = roots.add(vm.newScope(vm.global()));
        declareFreeVars(static_cast<EnvValue&>(vm.arena().deref(S)), nd, /*eagerReal=*/false);
        // The source alone, as the program's last expression: no binding names the function (it keeps the
        // name saved with it) or shifts the columns of its errors.
        // A function bound as `var f = InlineFunction(...)` is an ordinary function value (02-language-guide.md),
        // so it serializes; its source is the InlineFunction literal, which compiled alone is a value the
        // inline guarantee forbids. The guarantee is about the direct calls in the defining scope, which the
        // loader has none of, so the literal is compiled demoted, as --no-inline does (inlining changes speed,
        // never results).
        struct InliningDemoted {
            KiritoVM& vm;
            const bool was;
            explicit InliningDemoted(KiritoVM& v) : vm(v), was(v.inliningEnabled()) { vm.setInliningEnabled(false); }
            ~InliningDemoted() { vm.setInliningEnabled(was); }
            InliningDemoted(const InliningDemoted&) = delete;
            InliningDemoted& operator=(const InliningDemoted&) = delete;
        };
        Handle f;
        try {
            const InliningDemoted demoted(vm);
            f = roots.add(vm.evalIn(nd.s, S, "<deserialized function>", /*indexTopLevel=*/true));
        } catch (const KiritoError& e) {
            throw KiritoError(std::string("cannot deserialize function: ") + e.message());
        }
        if (vm.arena().deref(f).kind() != ValueKind::Function)
            throw KiritoError("cannot deserialize function: its source is not a function literal");
        static_cast<KiFunction&>(vm.arena().deref(f)).savedName = nd.s2;
        objs[i] = f;
        deserScope[i] = S;
    }
    // Pass 0b2: the `earlyBuilt` containers — allocated AND wired here, before any class body runs, so
    // an eager class-variable initializer that reads a captured container (directly or through a helper)
    // sees it populated rather than empty. Their members are leaves/modules/functions/early containers,
    // all built above; pass 1/2 skip them.
    for (uint32_t i = 0; i < n; ++i) {
        if (!earlyBuilt[i]) continue;
        switch (nodes[i].tag) {
            case Tag::List: { objs[i] = roots.add(vm.alloc(std::make_unique<ListVal>())); } break;
            case Tag::Set:  { objs[i] = roots.add(vm.alloc(std::make_unique<SetVal>()));  } break;
            case Tag::Dict: { objs[i] = roots.add(vm.alloc(std::make_unique<DictVal>())); } break;
            default: break;
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (!earlyBuilt[i]) continue;
        const Node& nd = nodes[i];
        if (nd.tag == Tag::List) {
            auto& l = static_cast<ListVal&>(vm.arena().deref(objs[i]));
            for (uint32_t id : nd.links) l.append(vm.arena(), objs[checkId(id)]);   // barriered
        } else if (nd.tag == Tag::Set) {
            auto& s = static_cast<SetVal&>(vm.arena().deref(objs[i]));
            for (uint32_t id : nd.links) s.add(vm.arena(), objs[checkId(id)]);
        } else if (nd.tag == Tag::Dict) {
            auto& d = static_cast<DictVal&>(vm.arena().deref(objs[i]));
            for (std::size_t k = 0; k + 1 < nd.links.size(); k += 2)
                d.set(vm.arena(), objs[checkId(nd.links[k])], objs[checkId(nd.links[k + 1])]);
        }
    }
    // Pass 0c: classes, in eager-dependency order — a class's base and class-variable initializers run
    // when it is rebuilt, so any user class they reference must exist first. Method references are lazy
    // (placeholders), so mutually recursive classes still deserialize. Re-running the source also
    // re-registers the class by name, so instances (built below) find it.
    {
        std::vector<uint32_t> pending;
        for (uint32_t i = 0; i < n; ++i) if (nodes[i].tag == Tag::Class) pending.push_back(i);
        std::vector<char> built(n, 0);
        // Clamp the eager count against the real pair count: a corrupt blob could claim more eager free
        // variables than it carries, and an unclamped loop would read past `links` (deserialize is a
        // trust boundary). A legitimate blob always has eagerCount <= links.size()/2.
        auto eagerCountOf = [&](const Node& nd) {
            return std::min(static_cast<std::size_t>(nd.i), nd.links.size() / 2);
        };
        // The ids a class's eager initializers can dereference: its own eager free variables, plus —
        // transitively — everything reachable through a captured helper's free variables and a captured
        // container's members. An eagerly-called helper dereferences its OWN free variables, so those
        // must be real too (A10-2); reachability stops at an instance/native-stateful, which cannot
        // exist before pass 1/3 either way.
        auto eagerFrontier = [&](uint32_t start) {
            std::vector<uint32_t> out;
            std::vector<char> seen(n, 0);
            std::vector<uint32_t> stack;
            auto pushLinks = [&](uint32_t id, bool eagerOnly) {
                const Node& d = nodes[id];
                if (d.tag == Tag::Function || d.tag == Tag::Class) {
                    std::size_t lim = eagerOnly ? eagerCountOf(d) : d.links.size() / 2;
                    for (std::size_t k = 0; k < lim; ++k) stack.push_back(checkId(d.links[2 * k + 1]));
                } else if (d.tag == Tag::List || d.tag == Tag::Set || d.tag == Tag::Dict) {
                    for (uint32_t m : d.links) stack.push_back(checkId(m));
                }
            };
            pushLinks(start, /*eagerOnly=*/true);
            while (!stack.empty()) {
                uint32_t id = stack.back();
                stack.pop_back();
                if (seen[id]) continue;   // also terminates a capture cycle (self/mutual recursion)
                seen[id] = 1;
                out.push_back(id);
                pushLinks(id, /*eagerOnly=*/false);
            }
            return out;
        };
        // Precompute each pending class's eager frontier ONCE. It is purely structural (independent of
        // `built`), yet frontierDepsReady re-derives it on every readiness scan — up to O(C) scans x
        // O(C) classes x O(n) per frontier = O(C^2 * n) on a hostile many-class blob. Caching collapses
        // the whole ordering pass to O(C * n).
        std::vector<std::vector<uint32_t>> frontierCache(n);
        for (uint32_t i : pending) frontierCache[i] = eagerFrontier(i);
        // A class waits for the classes its own eager free variables NAME — its base and the classes a
        // class-variable initializer refers to directly. That is precisely what the body dereferences
        // by name, so it never demands an order the graph cannot give.
        // Deliberately NOT transitive: `eagerFreeVariables` cannot tell `var m = helper` (binds it) from
        // `var v = helper()` (calls it), so ordering a class after everything a captured helper could
        // reach would invent dependencies. Two classes that merely BIND helpers naming each other would
        // then each appear to need the other and neither could ever be built — a cycle error on a
        // perfectly well-founded graph. Reachability still drives bindEagerHelpers below, where
        // over-approximating is free: binding a value nothing reads costs nothing.
        auto eagerDepsReady = [&](uint32_t i) -> bool {
            const Node& nd = nodes[i];
            std::size_t eagerCount = eagerCountOf(nd);
            for (std::size_t k = 0; k < eagerCount; ++k) {
                uint32_t valId = checkId(nd.links[2 * k + 1]);
                if (nodes[valId].tag == Tag::Class && !built[valId]) return false;
            }
            return true;
        };
        // Bind, for real, the free variables of every function the class's eager initializers can reach.
        // Pass 0b could only bind None placeholders (their values may not have existed yet) and pass 3
        // is far too late — the initializers run HERE. Values still unbuilt at this point (an instance,
        // a native stateful) keep their placeholder; pass 3 finishes the job.
        auto bindEagerHelpers = [&](uint32_t i) {
            for (uint32_t id : frontierCache[i]) {
                if (nodes[id].tag != Tag::Function || !deserScope[id].slot) continue;
                const Node& d = nodes[id];
                auto& env = static_cast<EnvValue&>(vm.arena().deref(deserScope[id]));
                std::size_t pairs = d.links.size() / 2;
                for (std::size_t k = 0; k < pairs; ++k) {
                    Handle v = objs[checkId(d.links[2 * k + 1])];
                    if (v.slot) env.define(vm.arena(), nameOf(d.links[2 * k]), v);   // barriered
                }
            }
        };
        std::size_t remaining = pending.size();
        // Build one class node: reconnect to a same-named class already in the loading VM, or re-parse.
        auto buildOne = [&](uint32_t i) {
            const Node& nd = nodes[i];
            // Reconnect to a class of this name ALREADY defined in the loading VM rather than
            // rebuilding it — so deserializing an instance never clobbers the caller's live class of
            // the same name (and a same-VM round-trip returns the very same class object). The class
            // still travels in the blob purely so an ABSENT class can be rebuilt here.
            const Handle* existing = vm.findClassFuzzy(nd.s2);
            if (existing && vm.arena().deref(*existing).kind() == ValueKind::Class) {
                objs[i] = roots.add(*existing);   // no scope -> pass 3 skips it (nothing to wire)
                built[i] = 1;
                --remaining;
                return;
            }
            Handle S = roots.add(vm.newScope(vm.global()));
            // Pre-shell the instances / native statefuls / containers this class's eager initializers
            // capture by handle (directly or transitively), so declareFreeVars/bindEagerHelpers bind a
            // LIVE object rather than a dangling default handle. Their classes are built (guaranteed by
            // frontierDepsReady); their contents/attributes are wired later in passes 1-4.
            for (uint32_t id : frontierCache[i]) allocShell(id);
            declareFreeVars(static_cast<EnvValue&>(vm.arena().deref(S)), nd, /*eagerReal=*/true);
            bindEagerHelpers(i);
            try {
                vm.evalIn(nd.s, S, "<deserialized class>", /*indexTopLevel=*/true);
            } catch (const KiritoError& e) {
                throw KiritoError("cannot deserialize class '" + nd.s2 + "': " + e.message());
            }
            // The re-parse runs with no module context, so it defines the class under its BARE name;
            // resolve it fuzzily (the blob's name may be qualified `module:Class`).
            const Handle* c = vm.findClassFuzzy(nd.s2);
            if (!c)
                throw KiritoError("cannot deserialize class '" + nd.s2 + "': re-parse did not define it");
            objs[i] = roots.add(*c);
            deserScope[i] = S;
            built[i] = 1;
            --remaining;
        };
        // Tier-1 readiness: every CLASS reachable through this class's eager frontier (its own eager
        // links AND the free vars of the helpers they reach) is already built. This sees through a
        // captured helper that instantiates another class (A13-1) — `eagerDepsReady`, which looks only
        // at DIRECT links, cannot. Reachability is a sound over-approximation of the real dependency,
        // so where it is acyclic it gives the exact order.
        auto frontierDepsReady = [&](uint32_t i) -> bool {
            for (uint32_t id : frontierCache[i]) {
                const Node& fn = nodes[id];
                if (id != i && fn.tag == Tag::Class && !built[id]) return false;
                // An eagerly-captured instance is pre-shelled before this class's body runs, which needs
                // its class resolvable NOW (built in an earlier pass-0c step, or already live in the VM).
                // If the class is genuinely absent, frontierDepsReady never passes and the Tier-2 fallback
                // builds this class anyway, so allocShell raises the precise "class not defined" error.
                if (fn.tag == Tag::Object) {
                    const Handle* cls = vm.findClassFuzzy(fn.s);
                    if (!cls || vm.arena().deref(*cls).kind() != ValueKind::Class) return false;
                }
            }
            return true;
        };
        while (remaining > 0) {
            bool progressed = false;
            // Tier 1 (precise): build every class whose eager-frontier classes are all built.
            for (uint32_t i : pending)
                if (!built[i] && frontierDepsReady(i)) { buildOne(i); progressed = true; }
            if (progressed) continue;
            // Tier 2 (fallback): reachability reported a possibly-SPURIOUS cycle — two classes that
            // only BIND helpers naming each other look mutually dependent though neither dereferences
            // the other (`eagerFreeVariables` can't tell `var m = helper` from `var v = helper()`).
            // Relax to what the body DIRECTLY names and build ONE, then re-attempt the precise tier.
            for (uint32_t i : pending)
                if (!built[i] && eagerDepsReady(i)) { buildOne(i); progressed = true; break; }
            if (!progressed)
                throw KiritoError("cannot deserialize: cyclic class-definition dependency (a base class "
                                  "or class-variable initializer forms a cycle)");
        }
    }
    // Pass 1: containers (empty) + user instances + native stateful shells, so ids resolve before the
    // wiring passes. Instances look their class up by name — a class serialized alongside them was built
    // in pass 0c, so it is found. Leaves, modules, functions and classes were built above. allocShell is
    // idempotent, so any node a pass-0c eager class-var capture already shelled is left untouched.
    for (uint32_t i = 0; i < n; ++i) {
        if (earlyBuilt[i]) continue;   // leaves/modules/functions + the pass-0b2 containers
        allocShell(i);
    }
    // A Set element / Dict KEY that is a Stateful node (Bytes/DateTime/Matrix/…) or an Object instance
    // has a CONTENT-based hash whose payload/attributes are only restored later. Hashing it while it is
    // still empty would bucket it wrong (and an Object's _hash_ reading a not-yet-set attribute even
    // throws). So a Set/Dict with any such member is DEFERRED to pass 4 (A17-1). All other containers are
    // wired in pass 2, so that even inside a cycle a _setstate_ finds its state populated.
    auto contentHashedMember = [&](const Node& nd) {
        if (nd.tag == Tag::Set) {
            for (uint32_t id : nd.links) {
                Tag tg = nodes[checkId(id)].tag;
                if (tg == Tag::Stateful || tg == Tag::Object) return true;
            }
        } else if (nd.tag == Tag::Dict) {
            for (std::size_t k = 0; k + 1 < nd.links.size(); k += 2) {
                Tag tg = nodes[checkId(nd.links[k])].tag;
                if (tg == Tag::Stateful || tg == Tag::Object) return true;
            }
        }
        return false;
    };
    // Pass 2: wire containers and instance attributes (handles only — contents finish filling here).
    for (uint32_t i = 0; i < n; ++i) {
        const Node& nd = nodes[i];
        if (earlyBuilt[i]) continue;   // an early container was already wired in pass 0b2
        if (nd.tag == Tag::List) {
            auto& l = static_cast<ListVal&>(vm.arena().deref(objs[i]));
            for (uint32_t id : nd.links) l.append(vm.arena(), objs[checkId(id)]);  // barriered
        } else if (nd.tag == Tag::Set && !contentHashedMember(nd)) {
            auto& s = static_cast<SetVal&>(vm.arena().deref(objs[i]));
            for (uint32_t id : nd.links) s.add(vm.arena(), objs[checkId(id)]);
        } else if (nd.tag == Tag::Dict && !contentHashedMember(nd)) {
            auto& d = static_cast<DictVal&>(vm.arena().deref(objs[i]));
            for (std::size_t k = 0; k + 1 < nd.links.size(); k += 2)
                d.set(vm.arena(), objs[checkId(nd.links[k])], objs[checkId(nd.links[k + 1])]);
        } else if (nd.tag == Tag::Object) {
            auto& inst = static_cast<InstanceValue&>(vm.arena().deref(objs[i]));
            for (std::size_t k = 0; k + 1 < nd.links.size(); k += 2) {
                Object& key = vm.arena().deref(objs[checkId(nd.links[k])]);
                if (key.kind() != ValueKind::String)
                    throw KiritoError("cannot deserialize: instance attribute name is not a String");
                Handle av = objs[checkId(nd.links[k + 1])];
                gcWriteBarrier(vm.arena(), &inst, av);   // a promoted instance gaining a young attr mid-rebuild
                inst.attrs[static_cast<StrVal&>(key).value()] = av;
            }
        }
    }
    // Pass 3: bind every function/class's captured free variables to their real values, overwriting the
    // pass-0b/0c placeholders. Deferred to here so closures over one another — cycles, self-recursion,
    // forward references — all resolve now that every object in the graph exists, and done before pass 4,
    // whose _setstate_/_hash_ methods use those variables.
    for (uint32_t i = 0; i < n; ++i) {
        if (nodes[i].tag != Tag::Function && nodes[i].tag != Tag::Class) continue;
        if (!deserScope[i].slot) continue;  // a class reconnected to an existing one -> no scope to wire
        const Node& nd = nodes[i];
        auto& env = static_cast<EnvValue&>(vm.arena().deref(deserScope[i]));
        std::size_t pairs = nd.links.size() / 2;
        for (std::size_t k = 0; k < pairs; ++k)
            env.define(vm.arena(), nameOf(nd.links[2 * k]), objs[checkId(nd.links[2 * k + 1])]);
    }
    // Pass 4: restore the Stateful nodes and wire the deferred containers, members before owners, so a
    // _setstate_ sees the finished contents of its state and a container hashes finished keys. Only a cycle
    // can hide a member: the node that closes it is seen as it is at that moment.
    std::vector<char> wired(n);
    for (uint32_t i = 0; i < n; ++i) wired[i] = !contentHashedMember(nodes[i]);
    enum class Visit : char { Unseen, Open, Done };
    std::vector<Visit> visited(n, Visit::Unseen);
    std::vector<std::vector<uint32_t>> waiting(n);   // unrestored key -> the containers to wire after it
    // The j-th link in walking order: all keys of a Dict before its values, so that it can be wired as
    // early as possible when a value refers back to it.
    auto linkAt = [&](const Node& nd, std::size_t j) -> uint32_t {
        std::size_t pairs = nd.links.size() / 2;
        if (nd.tag != Tag::Dict) return checkId(nd.links[j]);
        return checkId(j < pairs ? nd.links[2 * j] : nd.links[2 * (j - pairs) + 1]);
    };
    auto unrestoredKey = [&](const Node& nd) -> std::optional<uint32_t> {
        for (std::size_t k = 0; k < nd.links.size(); k += nd.tag == Tag::Dict ? 2 : 1)
            if (uint32_t id = checkId(nd.links[k]); nodes[id].tag == Tag::Stateful && visited[id] != Visit::Done) return id;
        return std::nullopt;
    };
    auto wireDeferred = [&](uint32_t i) {
        const Node& nd = nodes[i];
        wired[i] = 1;
        if (nd.tag == Tag::Set) {
            auto& s = static_cast<SetVal&>(vm.arena().deref(objs[i]));
            for (uint32_t id : nd.links) s.add(vm.arena(), objs[checkId(id)]);
        } else {
            auto& d = static_cast<DictVal&>(vm.arena().deref(objs[i]));
            for (std::size_t k = 0; k + 1 < nd.links.size(); k += 2)
                d.set(vm.arena(), objs[checkId(nd.links[k])], objs[checkId(nd.links[k + 1])]);
        }
    };
    auto wireOrWait = [&](uint32_t i) {
        if (wired[i]) return;
        if (auto key = unrestoredKey(nodes[i])) waiting[*key].push_back(i);
        else wireDeferred(i);
    };
    auto restoreStateful = [&](uint32_t i) {
        const Node& nd = nodes[i];
        if (nd.links.empty()) throw KiritoError("cannot deserialize '" + nd.s + "': missing state");
        auto setm = serdeMethod(vm, objs[i], "_setstate_");
        if (!setm)
            throw KiritoError("cannot deserialize '" + nd.s + "': it defines _getstate_ but no _setstate_");
        std::array<Handle, 1> args{objs[checkId(nd.links[0])]};
        vm.arena().deref(*setm).call(vm, args);
    };
    auto finish = [&](uint32_t i) {
        if (nodes[i].tag == Tag::Stateful) restoreStateful(i);
        visited[i] = Visit::Done;
        wireOrWait(i);
        for (uint32_t container : waiting[i]) wireOrWait(container);
    };
    auto restoreFrom = [&](uint32_t start) {
        if (visited[start] != Visit::Unseen) return;
        std::vector<std::pair<uint32_t, std::size_t>> path{{start, 0}};   // an open node and its next link
        visited[start] = Visit::Open;
        while (!path.empty()) {
            auto& [i, next] = path.back();
            if (next == nodes[i].links.size()) {
                uint32_t done = i;
                path.pop_back();
                finish(done);
                continue;
            }
            uint32_t child = linkAt(nodes[i], next++);
            if (visited[child] == Visit::Unseen) {
                visited[child] = Visit::Open;
                path.emplace_back(child, 0);
            } else if (visited[child] == Visit::Open && !wired[child] && !unrestoredKey(nodes[child])) {
                wireDeferred(child);   // a cycle: whoever refers back to this container may read it
            }
        }
    };
    // Classes first: an instance has no link to its class, whose captured values its _setstate_ may use.
    for (uint32_t i = 0; i < n; ++i) if (nodes[i].tag == Tag::Class) restoreFrom(i);
    for (uint32_t i = 0; i < n; ++i) restoreFrom(i);
    return objs[rootId];
}

// The file halves of save/load, shared by both formats.
inline void saveBlob(const std::string& path, const std::string& blob) {
    requireNoNulPath(path, "save");
    auto file = openFileOrThrow(path, std::ios::binary | std::ios::out | std::ios::trunc, /*binary=*/true);
    file->streamWrite(blob);
    file->close();
}
inline std::string loadBlob(const std::string& path) {
    requireNoNulPath(path, "load");
    auto file = openFileOrThrow(path, std::ios::binary | std::ios::in, /*binary=*/true);
    std::stringstream content;
    content << file->stream.rdbuf();
    return content.str();
}

}  // namespace serde
}  // namespace kirito

#endif
