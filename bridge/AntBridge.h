/*
 * AntBridge.h - plain C bridge between agave (C++/MSVC-compatible) and Ant (GNU C23)
 *
 * Rules for this header:
 *   - no <ant.h> / <internal.h> include, no ant_value_t, no GNU extensions
 *   - everything is opaque; agave's C++ translation units only see this file
 *   - strings cross the boundary as UTF-8 copies owned by the caller
 */

#ifndef ANT_BRIDGE_H
#define ANT_BRIDGE_H

#include <stddef.h>   /* size_t, for the text-codec provider callbacks */

#ifdef __cplusplus
extern "C" {
#endif

/* Default is empty: the bridge is normally linked statically into the engine.
 * Define AGB_BUILD_DLL when building it as a separate DLL, AGB_USE_DLL when
 * consuming that DLL. */
#if defined(AGB_BUILD_DLL) && defined(_WIN32)
#  define AGB_API __declspec(dllexport)
#elif defined(AGB_USE_DLL) && defined(_WIN32)
#  define AGB_API __declspec(dllimport)
#else
#  define AGB_API
#endif

typedef struct AntbEngine AntbEngine;   /* one Ant isolate (= one JS global context) */
typedef struct AntbValue  AntbValue;    /* a handle to a JS value or object          */

/* Optional diagnostic sink. The bridge has no dependency on the embedder's
 * logger; the host installs one after loading the DLL. */
typedef void (*AntbLogFn)(const char* line, void* user);
AGB_API void antb_set_logger(AntbLogFn fn, void* user);

/* Native method callback.
 *   self  - the `this` value (usually the object the method was read from)
 *   args  - argument array (may be NULL when argc == 0)
 *   out   - storage the callback must fill with its return value
 * Returns 1 on success, 0 to make the call throw / return undefined. */
typedef int (*AntbNativeFn)(AntbEngine* engine, AntbValue* self,
                            AntbValue** args, int argc, AntbValue* out, void* user);

/* property hook used by antb_define_property */
typedef int (*AntbGetterFn)(AntbEngine* engine, AntbValue* self,
                            const char* name, AntbValue* out, void* user);

/* setter counterpart; return 1 when the value was accepted */
typedef int (*AntbSetterFn)(AntbEngine* engine, AntbValue* self,
                            const char* name, const AntbValue* value, void* user);

/* ---- lifecycle ---------------------------------------------------------- */

/* `stack_anchor` must be the address of a local variable in the calling thread
 * (Ant uses it to bound the JS stack). Returns NULL on failure. */
AGB_API AntbEngine* antb_engine_create(const void* stack_anchor);

AGB_API void antb_engine_destroy(AntbEngine* engine);

/* ---- realms: one isolate, many globals ---------------------------------- */
/* A realm is an independent global object with its own intrinsics (Array,
 * Object, ... all differ), its own global lexical scope and its own microtask
 * queue, sharing one VM - the same thing node's vm.createContext() uses.
 * agave maps one realm per document/frame (docs/design-per-frame-realm.md).
 *
 * Objects from another realm can be used directly (same VM); identity checks
 * like `parent.Array === Array` and `x instanceof ParentArray` are then false,
 * which is the spec behaviour.
 *
 * antb_realm_create() leaves the caller in the realm it was in before the call.
 * The returned handle stays valid until the realm is collected; use
 * antb_realm_collect() to drop unreferenced ones (call it after a GC). */
typedef struct AntbRealm AntbRealm;

AGB_API AntbRealm* antb_realm_create(AntbEngine* engine);
/* Switches the isolate into `realm`; returns the realm that was current. */
AGB_API AntbRealm* antb_realm_enter(AntbEngine* engine, AntbRealm* realm);
AGB_API AntbRealm* antb_realm_current(AntbEngine* engine);
/* The realm's global object (the `window` of that frame). */
AGB_API AntbValue* antb_realm_global(AntbEngine* engine, AntbRealm* realm);
/* Frees realms that nothing references any more (after antb_gc()). */
AGB_API void antb_realm_collect(AntbEngine* engine);

/* Drops the wrapper objects created in `realm` (and their permanent pins):
 * call it when a frame's realm goes away. */
AGB_API void antb_release_realm(AntbEngine* engine, AntbRealm* realm);

/* 1 when both handles denote the same value (useful for identity checks:
 * a realm's `Array` must not be identical to another realm's). */
AGB_API int antb_value_identical(const AntbValue* a, const AntbValue* b);

/* ---- evaluation --------------------------------------------------------- */

/* Evaluates `src` (UTF-8, `len` bytes, may contain NUL) in the global scope.
 * On a JS exception returns NULL and, when `err` is not NULL, stores a
 * malloc'd UTF-8 message there (release with antb_free). */
AGB_API AntbValue* antb_eval(AntbEngine* engine, const char* src, int len, char** err);

/* Evaluates `src` with classic <script> semantics (a program): top-level
 * var/function declarations become properties of the global object, which is
 * what page scripts do and what the property inline caches cover. antb_eval()
 * keeps direct-eval semantics (bindings live in an eval environment), and
 * reads of those bindings miss the caches in JITed code - measurably ~20x
 * slower on real page scripts. Use this for <script>/prelude/polyfills. */
AGB_API AntbValue* antb_eval_script(AntbEngine* engine, const char* src, int len, char** err);

/* ES module support: evaluates `src` as a module whose URL is `filename`
 * (relative imports resolve against it), and installs the http(s) fetcher used
 * for module bodies. The fetcher must return a malloc'd NUL-terminated buffer. */
typedef char* (*AntbModuleFetcher)(const char* url, unsigned long* out_size);
AGB_API AntbValue* antb_eval_module(AntbEngine* engine, const char* src, int len,
                                    const char* filename, char** err);
AGB_API void antb_set_uncaught_nonfatal(AntbEngine* engine, int on);
AGB_API void antb_print_js_stack(AntbEngine* engine);
/* Crash path: dump the most recently created engine's JS stack. */
AGB_API void antb_print_last_js_stack(void);
/* Debugger path: same stacks, written to `path` instead of stderr. Unbuffered,
 * so a fault inside the VM walk still leaves the frames printed so far.
 * `path` NULL/empty means antb_dump_path. Returns 1 on success. */
AGB_API int antb_dump_js_stack_to_file(AntbEngine* engine, const char* path);
AGB_API int antb_dump_last_js_stack_to_file(const char* path);

/* Legacy text codecs (gbk / big5 / shift_jis / ...) for TextDecoder.
 *
 * ant ships no CJK tables of its own. An embedder that already owns them
 * registers a provider once, before creating engines; ant asks it for any label
 * its built-in table does not know and routes decode through it. Passing NULL
 * unregisters. Built-in encodings (utf-8, latin1, utf-16) never consult it.
 *
 *   resolve(user, label, len, out, cap) -> 1 when the label is known; writes a
 *       NUL-terminated canonical name into out (e.g. "gbk").
 *   decode(user, label, in, in_len, out, out_cap, fatal) -> bytes written as
 *       UTF-8, or -1 for invalid input.
 *
 * Both callbacks run on the engine thread and must not call back into ant. */
typedef struct AntbTextCodecProvider {
    int  (*resolve)(void* user, const char* label, size_t len, char* out, size_t cap);
    long (*decode)(void* user, const char* label,
                   const unsigned char* in, size_t in_len,
                   char* out, size_t out_cap, int fatal);
    void* user;
} AntbTextCodecProvider;

AGB_API void antb_set_text_codec_provider(const AntbTextCodecProvider* provider);

/* Host-driven abort of a stuck page script (Reload/Stop while a loop never
 * returns). Safe from any thread; the VM raises a termination error that page
 * code cannot catch and unwinds to the top-level eval. A request that arrives
 * while nothing is running is cleared by the next top-level eval.
 *
 * Interrupt polling is armed once, on the engine thread, by
 * antb_engine_create(); this call only flips the isolate flag. Worker isolates
 * are not covered (they have their own terminate()). */
AGB_API void antb_interrupt_all_engines(void);

/* Depth of the VM's JS call stack right now, 0 when no page script is running.
 * Safe to poll from another thread: it reads the engine table under a lock (so
 * a concurrent engine create/destroy cannot free an isolate under it), but it
 * is still just a field read, not a handshake. This is what lets a host tell
 * "the page is busy with JS" (interruptible) from "the engine is wedged outside
 * JS" (interrupting it would do nothing). */
AGB_API unsigned int antb_engines_js_depth(void);

/* Writable scratch path for debugger-driven dumps: cdb cannot put a string
 * literal into .call, so tooling writes the filename here first
 * (`eza antjsb!antb_dump_path "E:/tmp/js.txt"`) and passes its address. */
AGB_API extern char antb_dump_path[512];
AGB_API void antb_set_module_fetcher(AntbModuleFetcher fn);

/* Browser import maps: resolves *bare* module specifiers through the current
 * document's <script type="importmap">. `base` is the importing module's URL;
 * the resolver returns a malloc'd, fully resolved URL, or NULL when its map has
 * no matching entry (the engine then uses its own resolution).
 *
 * Install once, before creating engines. The resolver runs on the engine thread
 * inside module resolution and must not call back into ant (no JS/eval) - a
 * host looks up its per-document map and joins the URL itself. */
typedef char* (*AntbImportMapResolver)(const char* specifier, const char* base);
AGB_API void antb_set_import_map_resolver(AntbImportMapResolver fn);

/* Name used in stack traces for the next evaluations (usually the script URL). */
AGB_API void antb_set_filename(AntbEngine* engine, const char* name);

/* Runs one non-blocking pass of the engine event loop: timers, immediates and
 * microtasks. Call once per frame. */
AGB_API void antb_pump(AntbEngine* engine);

/* Pending-exception report from timer/immediate callbacks (NULL when clean). */
AGB_API char* antb_take_pending_error(AntbEngine* engine);

/* Name of the most recent bridged callback entered (diagnostics only). */
AGB_API const char* antb_last_call(void);

/* Installs a hook that runs before every bridged native callback, receiving the
 * engine that owns the method (used to switch per-view JS contexts). NULL
 * removes it. */
AGB_API void antb_set_context_activate(void (*fn)(AntbEngine* engine));

/* Installs the matching hook that runs after that callback returns, before the
 * JS value is handed back. ant restores its own realm after the call, but the
 * host's derived state (the current document of a per-view/per-frame binding)
 * is switched *before* the callback and would otherwise stay on the callee's
 * realm: enter/leave must be paired so the host can restore it. NULL removes
 * it. */
AGB_API void antb_set_context_leave(void (*fn)(AntbEngine* engine));

/* ---- value inspection --------------------------------------------------- */

AGB_API double antb_to_number(const AntbValue* value);

/* malloc'd UTF-8 representation (release with antb_free); never NULL. */
AGB_API char* antb_to_utf8(const AntbValue* value);

AGB_API int antb_is_number(const AntbValue* value);
AGB_API int antb_is_string(const AntbValue* value);
AGB_API int antb_is_boolean(const AntbValue* value);
AGB_API int antb_is_function(const AntbValue* value);
/* 1 when both wrappers refer to the same JS value (used by removeEventListener). */
AGB_API int antb_value_same(const AntbValue* a, const AntbValue* b);

AGB_API void antb_value_release(AntbValue* value);

/* ---- objects (task 2-1) ------------------------------------------------- */

/* Creates a plain JS object. */
AGB_API AntbValue* antb_make_object(AntbEngine* engine);

/* Creates a JS string from UTF-8. */
AGB_API AntbValue* antb_make_string(AntbEngine* engine, const char* utf8);

/* Creates a JS number. */
AGB_API AntbValue* antb_make_number(AntbEngine* engine, double v);

/* Creates a JS boolean (true/false, not 1/0). */
AGB_API AntbValue* antb_make_boolean(AntbEngine* engine, int v);

/* Creates the JS null value (history.state is null, not undefined). */
AGB_API AntbValue* antb_make_null(AntbEngine* engine);

/* Creates an empty array; antb_array_push appends to it. */
AGB_API AntbValue* antb_make_array(AntbEngine* engine);
AGB_API void antb_array_push(AntbEngine* engine, AntbValue* array, const AntbValue* value);

/* Element access for arrays created by antb_make_array. */
AGB_API AntbValue* antb_array_get(AntbValue* array, int index);

/* Deletes `name` from obj (used by removeAttribute style APIs). */
AGB_API void antb_delete_prop(AntbEngine* engine, AntbValue* obj, const char* name);

/* obj.name = value */
AGB_API void antb_set_prop(AntbEngine* engine, AntbValue* obj, const char* name, const AntbValue* value);

/* obj.name, or NULL when the property does not exist / is undefined. */
AGB_API AntbValue* antb_get_prop(AntbEngine* engine, AntbValue* obj, const char* name);

/* Attaches an opaque C pointer to a JS object (the equivalent of
 * JSObjectSetPrivate). Retrieve it from a native callback with
 * antb_get_native(self, tag). */
AGB_API void  antb_set_native(AntbValue* obj, void* ptr, unsigned tag);
AGB_API void* antb_get_native(const AntbValue* obj, unsigned tag);

/* obj.name = function(...) { ... }. `user` is handed back to the callback. */
AGB_API void antb_define_method(AntbEngine* engine, AntbValue* obj, const char* name,
                                AntbNativeFn fn, void* user);

/* obj.name becomes an accessor whose getter is `fn`. */
AGB_API void antb_define_property(AntbEngine* engine, AntbValue* obj, const char* name,
                                  AntbGetterFn fn, void* user);

/* Same, with a setter: `obj.name = v` calls `setter`. */
AGB_API void antb_define_property_rw(AntbEngine* engine, AntbValue* obj, const char* name,
                                     AntbGetterFn getter, AntbSetterFn setter, void* user);

/* The global object of the engine. */
AGB_API AntbValue* antb_global(AntbEngine* engine);

/* Calls a JS function value with `this` = `self`. */
AGB_API AntbValue* antb_call(AntbEngine* engine, const AntbValue* fn, const AntbValue* self,
                             AntbValue** args, int argc, char** err);

/* Sets out->v from an existing handle (used by callbacks to return a value). */
AGB_API void antb_value_assign(AntbValue* out, const AntbValue* value);

/* ---- wrapper cache (task 2-2) ------------------------------------------- *
 * DOM requires that a C object maps to exactly one JS wrapper, so that
 * `el === document.getElementById('x')` holds and event listeners keep working.
 * antb_wrap_native() returns the existing wrapper for (ptr, tag) or creates one,
 * registers it as a GC root, and attaches `ptr` via antb_set_native(). */
AGB_API AntbValue* antb_wrap_native(AntbEngine* engine, void* ptr, unsigned tag);

/* Same, but the wrapper is owned by `owner` (the document that owns the
 * native object). When the owner goes away, antb_release_owner() drops the
 * wrappers, so the next document never gets a wrapper of the old one. */
AGB_API AntbValue* antb_wrap_native_owner(AntbEngine* engine, void* ptr, unsigned tag, void* owner);

/* Releases the wrappers that belong to `owner`. The GC roots of those
 * wrappers stay until the engine is destroyed (ant's GC cannot unpin), but
 * the cache stops handing them out. */
AGB_API void antb_release_owner(AntbEngine* engine, void* owner);

/* Makes a copy of `value` that survives garbage collection (the handle leaks on
 * purpose; use it for stored callbacks such as DOM event listeners). */
AGB_API AntbValue* antb_retain(const AntbValue* value);

/* JS truthiness of a value (used to assert `a === b` results). */
AGB_API int antb_to_boolean(const AntbValue* value);

/* Forces a full garbage collection (used by tests to prove wrappers stay alive). */
AGB_API void antb_gc(AntbEngine* engine);

/* ---- classes / prototypes (task 2-2) ------------------------------------ *
 * DOM methods must live on a shared prototype, not on every instance, or the
 * method-slot pool is exhausted immediately. A class owns a prototype object
 * whose methods/properties are shared by all wrappers of that class. */
typedef struct AntbClass AntbClass;

AGB_API AntbClass* antb_class_create(AntbEngine* engine, const char* name);

AGB_API void antb_class_add_method(AntbEngine* engine, AntbClass* klass,
                                   const char* name, AntbNativeFn fn, void* user);

AGB_API void antb_class_add_property(AntbEngine* engine, AntbClass* klass,
                                     const char* name, AntbGetterFn fn, void* user);

/* Wraps a C object as an instance of `klass`, caching per (ptr, tag). */
AGB_API AntbValue* antb_wrap_native_as(AntbEngine* engine, AntbClass* klass,
                                       void* ptr, unsigned tag);

/* Same, but the wrapper is owned by `owner` (the document that owns the
 * native object). */
AGB_API AntbValue* antb_wrap_native_as_owner(AntbEngine* engine, AntbClass* klass,
                                             void* ptr, unsigned tag, void* owner);

/* ---- interfaces (DOM bindings) ------------------------------------------ *
 * A plain class has a prototype object but no constructor, no parent and no
 * @@toStringTag: a wrapper answers `instanceof` only against that one class.
 * An INTERFACE adds the WebIDL shape:
 *
 *   HTMLInputElement.prototype -> HTMLElement.prototype -> ... -> Object.prototype
 *   HTMLInputElement (constructor, [[Prototype]] = HTMLElement)
 *   HTMLInputElement.prototype.constructor === HTMLInputElement
 *   HTMLInputElement.prototype[Symbol.toStringTag] === "HTMLInputElement"
 *
 * so wrappers created with antb_wrap_native_as() answer instanceof,
 * Object.getPrototypeOf, constructor and Object.prototype.toString the way a
 * browser does. The constructor is NOT constructible: calling `new
 * HTMLInputElement()` throws a TypeError ("Illegal constructor"), as WebIDL
 * requires for ordinary interfaces. */

/* Creates an interface; `parent` may be NULL (the prototype then inherits from
 * Object.prototype). */
AGB_API AntbClass* antb_class_create_iface(AntbEngine* engine, const char* name,
                                           AntbClass* parent);

/* Re-parents an interface to an existing prototype/constructor pair. Used when
 * the host already has the parent interface as a JS builtin (the engine's own
 * `EventTarget`): the bridge must not create a second, unrelated one, or
 * `el instanceof EventTarget` would test the wrong prototype. `parent_ctor`
 * may be NULL when the builtin has no constructor object. */
AGB_API void antb_class_set_parent_value(AntbEngine* engine, AntbClass* klass,
                                         AntbValue* parent_proto,
                                         AntbValue* parent_ctor);

/* Class-level getter+setter pair, dispatched by property name; the empty name
 * registers the catch-all the host facade falls back to. */
AGB_API int antb_class_set_property_rw(AntbEngine* engine, AntbClass* klass,
                                       const char* name,
                                       AntbGetterFn getter, AntbSetterFn setter,
                                       void* user);

/* Defines a WebIDL-style attribute accessor on the interface prototype:
 *   receiver.name        calls getter(engine, receiver, "name", out, user)
 *   receiver.name = v    calls setter(engine, receiver, "name", &v, user)
 * The accessor is enumerable and configurable, like a WebIDL attribute, and
 * the class catch-all ("") yields to it, so `'name' in receiver`,
 * Object.getOwnPropertyDescriptor(Interface.prototype, ...) and for-in behave
 * the way a browser's bindings do. `setter` may be NULL for a read-only
 * attribute. */
AGB_API int antb_class_define_attribute(AntbEngine* engine, AntbClass* klass,
                                        const char* name,
                                        AntbGetterFn getter, AntbSetterFn setter,
                                        void* user);

/* Static constant on the interface object: antb_class_add_constant(Node,
 * "ELEMENT_NODE", 1) makes HTMLDivElement.ELEMENT_NODE work through the
 * constructor's [[Prototype]] chain. */
AGB_API void antb_class_add_constant(AntbEngine* engine, AntbClass* klass,
                                     const char* name, double value);

/* Installs one interface's constructor on the CURRENT realm's global object
 * (non-enumerable). An existing global of that name is left alone, so a host
 * builtin such as EventTarget keeps its native constructor. */
AGB_API void antb_class_expose(AntbEngine* engine, AntbClass* klass);

/* Same for every interface of this engine: call it once per realm before the
 * page scripts (and before the host's own shims) run. */
AGB_API void antb_expose_classes(AntbEngine* engine);

/* Internal helpers (still exported so the C++ side can use them):
 * antb_class_set_property registers a getter in the class table,
 * antb_class_install_properties attaches the dispatching getter to one instance. */
AGB_API int  antb_class_set_property(AntbEngine* engine, AntbClass* klass,
                                     const char* name, AntbGetterFn fn, void* user);
AGB_API void antb_class_install_properties(AntbEngine* engine, AntbClass* klass,
                                           AntbValue* instance);/* Declares the object's own keys as 0..length-1 (Object.keys, for-in, spread),
 * which is what a NodeList/HTMLCollection wrapper needs. `length` is asked
 * through the existing property dispatch, so the object must answer it. */
AGB_API void antb_object_set_indexed_keys(AntbEngine* engine, AntbValue* obj);
/* ---- custom element construction (issues #18/#22) ---------------------- *
 * antb_construct runs a constructor exactly like Reflect.construct(); the DOM
 * bridge uses it to run a custom element's constructor when an element is created
 * or upgraded. antb_object_adopt_native registers an already-created JS object
 * (the one the constructor produced, whose prototype is the user class) as the
 * wrapper of a node, so document.createElement() hands back that same object and
 * later wraps of the node return it too. A host installs an AntbConstructFn with
 * antb_set_construct_hook to make interface constructors callable for registered
 * custom element classes; declining keeps the WebIDL "Illegal constructor" error. */
typedef int (*AntbConstructFn)(AntbEngine* engine, AntbValue* newTarget,
                               AntbValue** args, int argc, AntbValue* out);

AGB_API AntbValue* antb_construct(AntbEngine* engine, const AntbValue* ctor,
                                  AntbValue** args, int argc);
AGB_API int  antb_object_adopt_native(AntbEngine* engine, AntbValue* obj,
                                      AntbClass* klass, void* ptr, unsigned tag,
                                      void* owner);
AGB_API void antb_set_construct_hook(AntbEngine* engine, AntbConstructFn fn);

/* ---- custom element construction (issues #18/#22) ---------------------- *
 * antb_construct runs a constructor exactly like Reflect.construct(); the DOM
 * bridge uses it to run a custom element's constructor when an element is created
 * or upgraded. antb_object_adopt_native registers an already-created JS object
 * (the one the constructor produced, whose prototype is the user class) as the
 * wrapper of a node, so document.createElement() hands back that same object and
 * later wraps of the node return it too. A host installs an AntbConstructFn with
 * antb_set_construct_hook to make interface constructors callable for registered
 * custom element classes; declining keeps the WebIDL "Illegal constructor" error. */
typedef int (*AntbConstructFn)(AntbEngine* engine, AntbValue* newTarget,
                               AntbValue** args, int argc, AntbValue* out);

AGB_API AntbValue* antb_construct(AntbEngine* engine, const AntbValue* ctor,
                                  AntbValue** args, int argc);
AGB_API int  antb_object_adopt_native(AntbEngine* engine, AntbValue* obj,
                                      AntbClass* klass, void* ptr, unsigned tag,
                                      void* owner);
AGB_API void antb_set_construct_hook(AntbEngine* engine, AntbConstructFn fn);

/* Replaces an object's [[Prototype]]. Used by the DOM facade for custom element
 * upgrades: the wrapper's prototype becomes the user class' prototype, so
 * `el instanceof MyElement` and the class' methods resolve, while the native
 * dispatch hook stays untouched. */
AGB_API void antb_object_set_proto(AntbValue* obj, const AntbValue* proto);

/* The object's [[Prototype]], or NULL when there is none. */
AGB_API AntbValue* antb_object_get_proto(AntbEngine* engine, AntbValue* obj);

/* ---- misc --------------------------------------------------------------- */

AGB_API void antb_free(void* p);

/* Engine-wide last error (UTF-8, owned by the engine; do not free). */
AGB_API const char* antb_last_error(const AntbEngine* engine);

#ifdef __cplusplus
}
#endif

#endif /* ANT_BRIDGE_H */
