/*
 * Indexed own keys for host objects (NodeList/HTMLCollection wrappers).
 *
 * A browser's NodeList is array-like: `Object.keys(list)` is ["0","1",...],
 * `hasOwnProperty("0")` is true and for-in lists the indexes. A bridge wrapper
 * only has a prototype and a dispatching getter, so before this the indexes were
 * reachable through `list[0]` but invisible to every enumerator.
 *
 * The embedder declares the object indexed (antb_object_set_indexed_keys) and
 * answers `length` through the normal property dispatch; the engine appends
 * 0..length-1 to its own-key set. This test checks Object.keys, for-in,
 * hasOwnProperty, spread (index writes into an array), and that a shrunken
 * length is reflected on the next query.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AntBridge.h"

#define INDEXED_TAG 0x49444E58u /* 'IDNX' */

static int g_count = 3;

static int indexed_get(AntbEngine* engine, AntbValue* self, const char* name,
                       AntbValue* out, void* user)
{
    AntbValue* v;

    (void)self;
    (void)user;

    if (!name)
        return 0;

    if (!strcmp(name, "length"))
        v = antb_make_number(engine, (double)g_count);
    else if (name[0] >= '0' && name[0] <= '9')
        v = antb_make_string(engine, name);       /* value == index, for the test */
    else
        return 0;

    if (!v)
        return 0;

    antb_value_assign(out, v);
    antb_value_release(v);
    return 1;
}

static int checkResult(AntbEngine* engine, const char* script, const char* what,
                       int (*accept)(const char*))
{
    char* err = NULL;
    AntbValue* result = antb_eval(engine, script, (int)strlen(script), &err);
    int ok = 0;

    (void)engine;

    if (!result) {
        printf("FAIL %s: %s\n", what, err ? err : "(no message)");
        if (err)
            free(err);
        return 1;
    }

    {
        char* text = antb_to_utf8(result);

        printf("%s: %s\n", what, text ? text : "(null)");
        if (text && accept(text))
            ok = 1;
        if (text)
            antb_free(text);
    }

    antb_value_release(result);
    if (err)
        free(err);
    return ok ? 0 : 1;
}

static int acceptFull(const char* text)
{
    return strstr(text, "\"keys\":\"0,1,2\"")
        && strstr(text, "\"forin\":\"0,1,2\"")
        && strstr(text, "\"own0\":true")
        && strstr(text, "\"in2\":true")
        && strstr(text, "\"value1\":\"1\"")
        && strstr(text, "\"spread\":\"0,1,2\"");
}

static int acceptShrunk(const char* text)
{
    return strcmp(text, "0") == 0;
}

int main(void)
{
    static const char* kScript =
        "(function () {\n"
        "  var list = window.__list;\n"
        "  var forin = [];\n"
        "  for (var k in list) forin.push(k);\n"
        "  forin.sort();\n"
        "  return JSON.stringify({\n"
        "    keys: Object.keys(list).join(','),\n"
        "    forin: forin.join(','),\n"
        "    own0: list.hasOwnProperty('0'),\n"
        "    in2: ('2' in list),\n"
        "    value1: list[1],\n"
        "    spread: [].concat.apply([], [[].slice.call(list)]).join(',')\n"
        "  });\n"
        "})()\n";

    static const char* kShrunk =
        "(function(){return Object.keys(window.__list).join(',');})()";

    volatile char stack_anchor = 0;
    AntbEngine* engine = antb_engine_create((const void*)&stack_anchor);
    AntbValue* global;
    AntbClass* klass;
    AntbValue* wrapped;
    int failures = 0;

    if (!engine) {
        printf("FAIL: engine create\n");
        return 1;
    }

    global = antb_global(engine);
    if (!global) {
        printf("FAIL: no global\n");
        return 1;
    }

    klass = antb_class_create_iface(engine, "TestList", NULL);
    if (!klass) {
        printf("FAIL: class create\n");
        return 1;
    }
    antb_class_set_property_rw(engine, klass, "", indexed_get, NULL, NULL);

    /* The native pointer is only an identity here: the getter answers from
     * g_count, so no real list is needed. */
    wrapped = antb_wrap_native_as(engine, klass, &g_count, INDEXED_TAG);
    if (!wrapped) {
        printf("FAIL: wrap\n");
        return 1;
    }
    antb_object_set_indexed_keys(engine, wrapped);
    antb_set_prop(engine, global, "__list", wrapped);
    antb_value_release(wrapped);
    antb_value_release(global);

    failures += checkResult(engine, kScript, "keys", acceptFull);

    g_count = 1;
    failures += checkResult(engine, kShrunk, "after shrink", acceptShrunk);

    antb_engine_destroy(engine);

    if (failures) {
        printf("FAIL: %d check(s)\n", failures);
        return 1;
    }

    printf("PASS\n");
    return 0;
}
