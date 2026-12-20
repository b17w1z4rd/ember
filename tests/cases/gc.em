// Allocate lots of garbage; live data must survive every collection.
let keep = [];
for (let i = 0; i < 20000; i = i + 1) {
  let tmp = [i, "s" + str(i), [i]];
  if (i % 1000 == 0) push(keep, tmp);
}
print(len(keep), keep[19][1]); // expect: 20 s19000
print(heap_bytes() > 0); // expect: true
// a cycle is collected (mark-sweep, not refcounting)
fn cycle() { let a = []; let b = [a]; push(a, b); return nil; }
for (let i = 0; i < 1000; i = i + 1) cycle();
print(gc() > 0); // expect: true
