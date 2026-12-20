fn make_counter() {
  let count = 0;
  fn inc() { count = count + 1; return count; }
  return inc;
}
let c1 = make_counter();
let c2 = make_counter();
c1(); c1();
print(c1(), c2()); // expect: 3 1

// two closures sharing one captured variable
fn pair() {
  let x = 0;
  let get = fn() { return x; };
  let set = fn(v) { x = v; };
  return [get, set];
}
let p = pair();
p[1](42);
print(p[0]()); // expect: 42

// each loop iteration captures a fresh variable
let fns = [];
for (let i = 0; i < 3; i = i + 1) {
  let j = i;
  push(fns, fn() { return j; });
}
print(fns[0](), fns[1](), fns[2]()); // expect: 0 1 2

// closure outliving several frames
fn outer() { let a = "a"; fn middle() { fn inner() { return a + "!"; } return inner; } return middle(); }
print(outer()()); // expect: a!
