/*
 * Host-compat bridge surface (canvas-cpp / qjs-shaped hosts).
 *
 * A host written against a reference-counted engine needs four things the
 * browser never asked for:
 *   - value handles it can root and drop (antb_pin / antb_release), so a value
 *     held on the C++ side survives a collection;
 *   - a way to raise a JS exception from native code (antb_throw*) and to read
 *     the value that unwound a failed call (antb_take_thrown);
 *   - promises, typed arrays and accessor installation from values;
 *   - a finalizer that runs when the object really goes away.
 *
 * Every case below fails loudly instead of returning a wrong answer, so this
 * doubles as the contract document for the qjs compatibility layer.
 */
#include <stdio.h>
#include <string.h>

#include "AntBridge.h"

static int g_failures = 0;

#define CHECK(cond, what)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what);             \
            ++g_failures;                                                     \
        }                                                                     \
    } while (0)

static int g_finalized = 0;

static void on_finalize(void* user)
{
    (void)user;
    ++g_finalized;
}

/* A method that throws a TypeError through the bridge. */
static int method_that_throws(AntbEngine* engine, AntbValue* self, AntbValue** args,
                              int argc, AntbValue* out, void* user)
{
    (void)self; (void)args; (void)argc; (void)out; (void)user;
    antb_throw_type_error(engine, "host says no");
    return 1;
}

static int method_seven(AntbEngine* engine, AntbValue* self, AntbValue** args,
                        int argc, AntbValue* out, void* user)
{
    AntbValue* v;

    (void)self; (void)args; (void)argc; (void)user;

    v = antb_make_number(engine, 7.0);
    if (!v)
        return 0;
    antb_value_assign(out, v);
    antb_value_release(v);
    return 1;
}

static int method_echo(AntbEngine* engine, AntbValue* self, AntbValue** args,
                       int argc, AntbValue* out, void* user)
{
    (void)self; (void)user;
    if (argc > 0 && args[0])
        antb_value_assign(out, args[0]);
    else
        antb_value_assign(out, antb_make_undefined(engine));
    return 1;
}

static AntbValue* eval(AntbEngine* engine, const char* src)
{
    char* err = NULL;
    AntbValue* v = antb_eval(engine, src, (int)strlen(src), &err);

    if (!v) {
        printf("  eval failed: %s\n    src: %s\n", err ? err : "(no error)", src);
        antb_free(err);
    }
    return v;
}

static double eval_number(AntbEngine* engine, const char* src)
{
    AntbValue* v = eval(engine, src);
    double n = v ? antb_to_number(v) : -12345.0;

    antb_value_release(v);
    return n;
}

/* --- 1. handles: pinned values survive, released ones are collected -------- */
static void test_handle_lifetime(AntbEngine* engine)
{
    AntbValue* obj = antb_make_object(engine);
    AntbValue* text = antb_make_string(engine, "alive");
    AntbValue* kept;

    CHECK(obj != NULL, "make_object");
    CHECK(text != NULL, "make_string");

    antb_pin(obj);
    antb_pin(text);
    antb_set_prop(engine, obj, "label", text);

    /* Ask the collector to run without any JS stack: the handle is the only
     * reference to both values now. */
    antb_gc(engine);

    kept = antb_get_prop(engine, obj, "label");
    CHECK(kept != NULL, "pinned object still readable after gc");
    if (kept) {
        char* s = antb_to_utf8(kept);
        CHECK(s && !strcmp(s, "alive"), "pinned string survived gc");
        antb_free(s);
        antb_value_release(kept);
    }

    antb_value_release(text);
    antb_release(obj);          /* unpin + free the handle */

    g_finalized = 0;
    {
        AntbValue* doomed = antb_make_object(engine);
        antb_set_finalizer(doomed, on_finalize, NULL);
        /* Not pinned and not reachable from JS: the next collection frees it
         * and the finalizer must run exactly once. */
        antb_gc(engine);
        CHECK(g_finalized == 1, "finalizer ran for an unpinned object");
        antb_value_release(doomed);
    }
}

/* --- 2. exceptions -------------------------------------------------------- */
static void test_exceptions(AntbEngine* engine)
{
    AntbValue* global = antb_global(engine);
    AntbValue* fn;
    AntbValue* result;
    AntbValue* thrown;
    AntbValue* name;
    char* err = NULL;

    fn = antb_make_function(engine, "explode", method_that_throws, NULL);
    CHECK(fn != NULL, "make_function");
    antb_define_value(engine, global, "explode", fn, ANTB_PROP_WRITABLE | ANTB_PROP_ENUMERABLE);
    antb_value_release(fn);

    /* JS sees a normal catchable TypeError. */
    {
        const char* src =
            "let seen = '';"
            "try { explode(); } catch (e) { seen = e.name + ':' + e.message; }"
            "seen";
        result = eval(engine, src);
        CHECK(result != NULL, "eval of the try/catch probe");
        if (result) {
            char* s = antb_to_utf8(result);
            CHECK(s && strstr(s, "TypeError") != NULL, "caught error is a TypeError");
            CHECK(s && strstr(s, "host says no") != NULL, "caught error carries the message");
            antb_free(s);
            antb_value_release(result);
        }
    }

    /* A failing call reports the thrown value, not just a string. */
    {
        AntbValue* bad = eval(engine, "(function(){ throw new RangeError('nope'); })");
        AntbValue* out;

        CHECK(bad != NULL, "eval of the throwing function");
        out = antb_call(engine, bad, NULL, NULL, 0, &err);
        CHECK(out == NULL, "antb_call reports the failure");
        CHECK(err != NULL && strstr(err, "nope") != NULL, "string error mentions the message");
        antb_free(err);
        err = NULL;

        thrown = antb_take_thrown(engine);
        CHECK(thrown != NULL, "antb_take_thrown returns the value");
        if (thrown) {
            name = antb_get_prop(engine, thrown, "name");
            if (name) {
                char* s = antb_to_utf8(name);
                CHECK(s && !strcmp(s, "RangeError"), "taken value is the original RangeError");
                antb_free(s);
                antb_value_release(name);
            } else {
                CHECK(0, "thrown value has a name");
            }
            antb_value_release(thrown);
        }
        CHECK(antb_take_thrown(engine) == NULL, "thrown slot is drained");
        antb_value_release(bad);
    }
}

/* --- 3. values, properties, elements ------------------------------------- */
static void test_values(AntbEngine* engine)
{
    AntbValue* obj = antb_make_object(engine);
    AntbValue* arr = antb_make_array(engine);
    AntbValue* getter;
    AntbValue* value;
    int32_t i32 = 0;
    uint32_t u32 = 0;
    double f64 = 0;

    CHECK(antb_is_undefined(antb_make_undefined(engine)), "is_undefined");
    CHECK(antb_is_null(antb_make_null(engine)), "is_null");
    CHECK(antb_is_object(obj), "is_object");
    CHECK(antb_is_array(arr), "is_array");
    CHECK(!antb_is_array(obj), "plain object is not an array");

    value = antb_make_number(engine, 3.75);
    CHECK(antb_to_int32(value, &i32) == 0 && i32 == 3, "to_int32 truncates");
    CHECK(antb_to_uint32(value, &u32) == 0 && u32 == 3, "to_uint32 truncates");
    CHECK(antb_to_float64(value, &f64) == 0 && f64 == 3.75, "to_float64");
    antb_value_release(value);

    CHECK(antb_is_number(antb_make_int32(engine, -7)), "make_int32");
    CHECK(antb_is_number(antb_make_float64(engine, 1.5)), "make_float64");

    /* define_value + element writes are visible from JS. */
    antb_define_value(engine, obj, "answer", antb_make_int32(engine, 42),
                      ANTB_PROP_WRITABLE | ANTB_PROP_ENUMERABLE | ANTB_PROP_CONFIGURABLE);
    antb_define_value(engine, antb_global(engine), "probe", obj, 0);

    antb_set_elem(engine, arr, 0, antb_make_string(engine, "zero"));
    antb_set_elem(engine, arr, 1, antb_make_string(engine, "one"));
    antb_define_value(engine, antb_global(engine), "list", arr, 0);

    CHECK(eval_number(engine, "probe.answer") == 42, "define_value is readable from JS");
    CHECK(eval_number(engine, "list.length") == 2, "set_elem grows the array");

    value = antb_get_elem(engine, arr, 1);
    if (value) {
        char* s = antb_to_utf8(value);
        CHECK(s && !strcmp(s, "one"), "get_elem");
        antb_free(s);
        antb_value_release(value);
    } else {
        CHECK(0, "get_elem returned a value");
    }

    /* Accessor installed from a function value. */
    getter = antb_make_function(engine, "get seven", method_seven, NULL);
    antb_define_getset(engine, obj, "computed", getter, NULL,
                       ANTB_PROP_ENUMERABLE | ANTB_PROP_CONFIGURABLE);
    antb_value_release(getter);
    CHECK(eval_number(engine, "probe.computed") == 7, "accessor is callable from JS");

    value = antb_get_prop(engine, obj, "computed");
    CHECK(value != NULL && antb_to_number(value) == 7, "accessor is readable from C");
    antb_value_release(value);
}

/* --- 4. typed arrays ----------------------------------------------------- */
static void test_typed_arrays(AntbEngine* engine)
{
    static const unsigned char src[4] = { 1, 2, 3, 4 };
    AntbValue* ta = antb_make_uint8array_copy(engine, src, sizeof(src));
    AntbValue* ab;
    unsigned char* bytes = NULL;
    size_t len = 0;

    CHECK(ta != NULL, "make_uint8array_copy");
    CHECK(antb_uint8array_data(ta, &bytes, &len) == 1, "uint8array_data");
    CHECK(len == 4, "uint8array length");
    CHECK(bytes && bytes[0] == 1 && bytes[3] == 4, "uint8array copied the bytes");
    if (bytes && len == 4) {
        bytes[0] = 99;
        CHECK(bytes[0] == 99, "uint8array bytes are writable in place");
    }

    antb_define_value(engine, antb_global(engine), "bytes", ta, 0);
    CHECK(eval_number(engine, "bytes.length") == 4, "typed array length from JS");
    CHECK(eval_number(engine, "bytes[0]") == 99, "in-place write visible from JS");
    CHECK(eval_number(engine, "bytes[3]") == 4, "js read of the last byte");

    ab = antb_make_arraybuffer_copy(engine, src, sizeof(src));
    CHECK(ab != NULL, "make_arraybuffer_copy");
    bytes = NULL;
    len = 0;
    CHECK(antb_arraybuffer_data(ab, &bytes, &len) == 1 && len == 4, "arraybuffer_data");
    antb_value_release(ab);
    antb_value_release(ta);
}

/* --- 5. promises --------------------------------------------------------- */
static void test_promise(AntbEngine* engine)
{
    AntbValue* resolve = NULL;
    AntbValue* reject = NULL;
    AntbValue* promise = antb_make_promise(engine, &resolve, &reject);
    AntbValue* global = antb_global(engine);

    CHECK(promise != NULL, "make_promise");
    CHECK(resolve != NULL, "resolve function");
    CHECK(reject != NULL, "reject function");
    if (!promise || !resolve || !reject) {
        antb_value_release(promise);
        antb_value_release(resolve);
        antb_value_release(reject);
        return;
    }

    antb_define_value(engine, global, "hostPromise", promise, 0);
    CHECK(eval(engine,
               "globalThis.__settled = 'pending';"
               "hostPromise.then(function (v) { globalThis.__settled = v; });"
               "1") != NULL, "then() registers a handler");

    antb_define_value(engine, global, "hostResolve", resolve, 0);

    {
        AntbValue* arg = antb_make_int32(engine, 1234);
        AntbValue* r = antb_call(engine, resolve, NULL, &arg, 1, NULL);

        CHECK(r != NULL, "resolve() call");
        antb_value_release(r);
        antb_value_release(arg);
    }

    antb_pump(engine);           /* microtasks run here */
    CHECK(eval_number(engine, "globalThis.__settled") == 1234,
          "promise handler saw the resolved value");

    antb_value_release(reject);
    antb_value_release(resolve);
    antb_value_release(promise);
}

int main(int argc, char** argv)
{
    volatile char stack_anchor = 0;
    AntbEngine* engine;
    const char* only = argc > 1 ? argv[1] : "";

    setvbuf(stdout, NULL, _IONBF, 0);
    antb_set_logger(NULL, NULL);

    engine = antb_engine_create((const char*)&stack_anchor);
    if (!engine) {
        printf("FAIL: engine create\n");
        return 1;
    }

    if (!*only || strchr(only, '1')) test_handle_lifetime(engine);
    if (!*only || strchr(only, '2')) test_exceptions(engine);
    if (!*only || strchr(only, '3')) test_values(engine);
    if (!*only || strchr(only, '4')) test_typed_arrays(engine);
    if (!*only || strchr(only, '5')) test_promise(engine);

    antb_engine_destroy(engine);

    if (g_failures) {
        printf("host-compat: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("host-compat: PASS\n");
    return 0;
}
