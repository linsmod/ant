// JSON.stringify / the reviver walk must use EnumerableOwnPropertyNames:
// OWN enumerable string keys only. It used to snapshot for-in keys, which also
// walks the prototype chain — a host object with an enumerable prototype
// accessor (a DOM node's `style`, whose value points back at the node) then
// looked circular to JSON.stringify instead of serializing as {}.
const assert = require('node:assert');

// Inherited data properties are ignored, own ones are kept.
const proto = { inherited: 1 };
const obj = Object.create(proto);
obj.own = 2;
assert.strictEqual(JSON.stringify(obj), '{"own":2}');

// An enumerable prototype accessor that points back at the receiver must not
// be visited (this is the DOM node + element.style shape).
function C() { this.o = 3; }
Object.defineProperty(C.prototype, 'style', {
  enumerable: true,
  get() { return { owner: this }; }
});
const c = new C();
assert.strictEqual(JSON.stringify(c), '{"o":3}');

// for-in still walks the prototype chain (unchanged).
const keys = [];
for (const k in c) keys.push(k);
keys.sort();
assert.deepStrictEqual(keys, ['o', 'style']);

// Own enumerable keys only, in property order, for the reviver walk too.
const seen = [];
JSON.parse('{"a":1,"b":2}', function (k, v) { seen.push(k); return v; });
seen.sort();
assert.deepStrictEqual(seen, ['', 'a', 'b']);

// An object whose only content lives on the prototype serializes as {}.
assert.strictEqual(JSON.stringify(Object.create({ x: { self: 1 } })), '{}');

console.log('PASS json own keys');
