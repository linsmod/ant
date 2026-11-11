// meson test -C build construct-value
//
// js_construct_value() is the bridge's entry point for running a host class'
// constructor: it takes the Reflect.construct() steps (prototype from the
// constructor, `this` created there, a returned object wins). The DOM bridge uses
// it to run a custom element's constructor, which is what makes class fields
// exist on a host-created element (issues #18/#22).
#include "internal.h"
#include "gc/roots.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  char stack_base;
  ant_t *js = ant_create(nullptr);
  ant_value_t global;
  ant_value_t ctor;
  ant_value_t instance;

  assert(js);
  js_setstackbase(js, &stack_base);
  GC_ROOT_SAVE(roots, js);

  global = js->global;
  GC_ROOT_PIN(js, global);

  {
    static const char *kScript =
      "var Plain = class { constructor() { this.field = 42; } };"
      "var Base = class { constructor() { return { base: 7 }; } };"
      "var Derived = class extends Base { constructor() { super(); this.field = 42; } };";
    ant_value_t r = js_eval_bytecode(js, kScript, strlen(kScript));

    if (is_err(r)) {
      const char *text = js_getstr(js, r, NULL);

      printf("FAIL defining the classes: %s\n", text ? text : "(no message)");
      return 1;
    }
  }

  /* A class without a base: the constructor runs and the prototype is the
   * class' own, so instanceof holds. */
  ctor = js_get(js, global, "Plain");
  assert(vtype(ctor) == kTypeFunction);
  instance = js_construct_value(js, ctor, NULL, 0);
  if (is_err(instance)) {
    printf("FAIL Plain: js_construct_value returned an error\n");
    return 1;
  }
  {
    ant_value_t field = js_get(js, instance, "field");

    if (vtype(field) != kTypeNumber || tod(field) != 42) {
      printf("FAIL Plain: field initializer did not run\n");
      return 1;
    }
  }

  /* A base constructor that returns an object: that object becomes `this`, and
   * the derived constructor keeps writing to it (the DOM bridge relies on this
   * shape when the base is the host's HTMLElement). */
  ctor = js_get(js, global, "Derived");
  assert(vtype(ctor) == kTypeFunction);
  instance = js_construct_value(js, ctor, NULL, 0);
  if (is_err(instance)) {
    printf("FAIL Derived: js_construct_value returned an error\n");
    return 1;
  }
  {
    ant_value_t field = js_get(js, instance, "field");
    ant_value_t base = js_get(js, instance, "base");

    if (vtype(field) != kTypeNumber || tod(field) != 42) {
      printf("FAIL Derived: the derived constructor did not run on the base object\n");
      return 1;
    }
    if (vtype(base) != kTypeNumber || tod(base) != 7) {
      printf("FAIL Derived: the base constructor's object was not adopted as `this`\n");
      return 1;
    }
  }

  GC_ROOT_RESTORE(js, roots);
  js_destroy(js);
  puts("PASS js_construct_value runs constructors and keeps a base object as this");
  return 0;
}



