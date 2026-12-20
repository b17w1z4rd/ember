let xs = [3, 1, 2];
push(xs, 10);
print(xs, len(xs));          // expect: [3, 1, 2, 10] 4
xs[0] = "x";
print(xs[0], xs[-1]);        // expect: x 10
print(pop(xs), xs);          // expect: 10 ["x", 1, 2]
print([1, 2] + [3]);         // expect: [1, 2, 3]
let nested = [[1, 2], [3, [4]]];
print(nested[1][1][0]);      // expect: 4
fn map(list, f) { let out = []; for (let i = 0; i < len(list); i = i + 1) push(out, f(list[i])); return out; }
print(map([1, 2, 3], fn(x) { return x * x; })); // expect: [1, 4, 9]
// insertion sort
fn sort(a) {
  for (let i = 1; i < len(a); i = i + 1) {
    let k = a[i]; let j = i - 1;
    while (j >= 0 and a[j] > k) { a[j + 1] = a[j]; j = j - 1; }
    a[j + 1] = k;
  }
  return a;
}
print(sort([5, 2, 9, 1, 5, 6])); // expect: [1, 2, 5, 5, 6, 9]
