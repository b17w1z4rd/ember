let s = "hello";
print(s + ", " + "world");   // expect: hello, world
print(len(s), s[0], s[-1]);  // expect: 5 h o
print("a" < "b", "abc" == "ab" + "c"); // expect: true true
print("tab\there");          // expect: tab	here
print(str(42) + "!");        // expect: 42!
print(type(s), type(1), type(nil), type([]), type(print)); // expect: string number nil list function
