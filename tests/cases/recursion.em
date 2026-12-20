fn fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
print(fib(20)); // expect: 6765
fn fact(n) { if (n <= 1) return 1; return n * fact(n - 1); }
print(fact(10)); // expect: 3628800
