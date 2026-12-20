fn f() { return f(); }
f();
// expect runtime error: stack overflow
