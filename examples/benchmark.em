// fib(30) + a closure-heavy loop + list churn, timed with clock()
fn fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
let t0 = clock();
print("fib(30) =", fib(30));
print("fib time:", clock() - t0);

let t1 = clock();
let adders = [];
for (let i = 0; i < 100000; i = i + 1) { let j = i; push(adders, fn(x) { return x + j; }); }
let sum = 0;
for (let i = 0; i < len(adders); i = i + 1) sum = sum + adders[i](1);
print("closures sum =", sum, "time:", clock() - t1);
