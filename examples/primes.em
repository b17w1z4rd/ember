// Sieve of Eratosthenes
fn sieve(n) {
  let is = [];
  for (let i = 0; i <= n; i = i + 1) push(is, true);
  is[0] = false; is[1] = false;
  for (let p = 2; p * p <= n; p = p + 1) {
    if (!is[p]) continue;
    for (let m = p * p; m <= n; m = m + p) is[m] = false;
  }
  let out = [];
  for (let i = 0; i <= n; i = i + 1) if (is[i]) push(out, i);
  return out;
}
let ps = sieve(100);
print(len(ps), "primes below 100:", ps);
