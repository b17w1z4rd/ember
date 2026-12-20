let total = 0;
for (let i = 0; i < 10; i = i + 1) {
  if (i % 2 == 0) continue;
  if (i > 7) break;
  total = total + i;
}
print(total); // expect: 16
let n = 0;
while (true) { n = n + 1; if (n == 5) break; }
print(n); // expect: 5
if (nil or false) print("no"); else print("yes"); // expect: yes
print(nil or "default", 1 and 2, false and boom); // expect: default 2 false
