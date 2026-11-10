// meson test -C build exotic-index-get
//
// A numeric index read on an exotic object used to go straight to
// buffer_typedarray_get_index(), which dereferences the object's native pointer
// as TypedArrayData. Every exotic object that is not a typed array therefore
// crashed reading obj[0] - the DOM bridge's NodeList/NamedNodeMap wrappers,
// which answer indexes through their own getter, hit exactly that.
//
// js_get_plain_index() is the fast path involved: it must decline (return false)
// for a non-typed-array exotic object, so the generic property lookup runs and
// reaches the object's own getter.
#include "internal.h"
#include "gc/roots.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static ant_value_t host_get(ant_t *js, ant_value_t obj, const char *key, size_t klen) {
  (void)js;
  (void)obj;
  if (klen == 1 && key[0] == '0') return js_mknum(42);
  return js_mkundef();
}

static void host_keys(ant_t *js, ant_value_t obj, ant_value_t arr, ant_offset_t *out_idx) {
  (void)obj;
  js_arr_set_index(js, arr, (*out_idx)++, js_mkstr(js, "0", 1));
}

static bool host_has(ant_t *js, ant_value_t obj, const char *key, size_t klen) {
  (void)js;
  (void)obj;
  return klen == 1 && key[0] == '0';
}

int main(void) {
  char stack_base;
  ant_t *js = ant_create(nullptr);
  ant_value_t obj;
  ant_value_t out;

  assert(js);
  js_setstackbase(js, &stack_base);

  GC_ROOT_SAVE(roots, js);

  /* A host wrapper: exotic, answers "0" through its getter, not a typed array. */
  obj = Ant_Object_CreateBare(js);
  assert(is_object_type(obj));
  GC_ROOT_PIN(js, obj);
  js_set_getter(obj, host_get);
  js_set_exotic_indexed(obj, host_keys, host_has);

  out = js_mkundef();
  if (js_get_plain_index(js, obj, 0, &out)) {
    printf("FAIL js_get_plain_index claimed the index of a non-typed-array exotic object\n");
    return 1;
  }

  {
    ant_value_t value = js_get(js, obj, "0");

    if (vtype(value) != kTypeNumber || tod(value) != 42) {
      printf("FAIL generic get did not reach the host getter\n");
      return 1;
    }
  }

  GC_ROOT_RESTORE(js, roots);
  js_destroy(js);
  puts("PASS exotic index reads decline to the generic path");
  return 0;
}
