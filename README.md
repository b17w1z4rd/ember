# ember

A small, fast scripting language implemented in C11. It has a **single-pass bytecode compiler**, a **stack-based virtual machine**, **first-class closures** with upvalues, and a precise **tri-colour mark-sweep garbage collector**. There are no dependencies beyond libc and libm.

```js
fn make_counter() {
  let count = 0;
  return fn() { count = count + 1; return count; };
}
let c = make_counter();
c(); c();
print(c());                                   // 3

let squares = [];
for (let i = 1; i <= 5; i = i + 1) push(squares, i * i);
print(squares, len(squares), squares[-1]);    // [1, 4, 9, 16, 25] 5 25
```

## Build and run

```bash
make
./ember examples/primes.em
./ember                     # REPL
make test                   # golden tests, normal + GC-stress mode
make asan && python3 tests/run.py ./ember
```

## Language

- Values: `nil`, booleans, 64-bit floats, interned immutable strings, mutable lists (negative indexing, `+` concatenation), and functions.
- `let` bindings with lexical block scope, `fn` declarations, anonymous `fn (...) { }` expressions, and recursion.
- `if/else`, `while`, C-style `for`, `break`/`continue` (both close captured loop variables correctly), and short-circuit `and`/`or`.
- Built-ins: `print len push pop str type clock floor sqrt gc heap_bytes`.
- Runtime errors come with a stack trace (`[line N] in fn`). Compile errors recover in panic mode, so several are reported per run.

## Implementation

```
source ─► scanner ─► Pratt parser ──emits──► bytecode chunk (per function)
                                               │
                     ┌─────────────────────────▼──────────────────────────┐
                     │ VM: value stack, call frames, open-upvalue list    │
                     │ dispatch loop with ip cached in a register         │
                     └─────────────────────────┬──────────────────────────┘
                                               ▼
                     GC: roots → gray stack → trace → weak intern table → sweep
```

| Piece | Notes |
|---|---|
| `compiler.c` | Scanner and Pratt parser that emit bytecode directly, with no AST. Locals resolve to stack slots at compile time. Captured variables are resolved through enclosing compilers into **upvalues**. `break`/`continue` use a loop stack with jump patching. |
| `vm.c` | 33 opcodes. Closures capture through a sorted list of *open* upvalues that point into the stack. These are *closed*, meaning copied into the heap, when their frame returns or their block ends, so two closures over the same variable see each other's writes. |
| `memory.c` | All allocation goes through `reallocate`, which tracks live bytes and triggers a collection when they pass `next_gc` (2× the surviving heap). Marking uses an explicit gray stack, so deep structures cannot overflow the C stack. Cycles are collected. |
| `table.c` | Open-addressing hash table with linear probing and tombstones. It is used for globals and for **string interning**, which makes string equality a pointer compare. The intern table is weak: unreachable strings are removed before the sweep. |
| `EMBER_DISASSEMBLE=1` | Dumps each function's bytecode as it is compiled. |

### Testing the GC

GC bugs (a forgotten root, an object that is not reachable during an allocation) usually only show up when a collection happens at exactly the wrong moment. With `EMBER_GC_STRESS=1` the VM **collects on every allocation**, and CI runs the full suite that way under **AddressSanitizer and UBSan**, so any use-after-free caused by a missing root fails the build.

```
$ EMBER_GC_STRESS=1 python3 tests/run.py ./ember
...
15/15 passed (GC stress)
```

The golden tests in `tests/cases/` cover arithmetic, strings, scoping, control flow, closures (shared captures, per-iteration captures, closures that outlive several frames), recursion, lists, GC with cycles, and the runtime and compile error paths (type errors, arity, out-of-range index, stack overflow, syntax errors).

## Performance

`examples/benchmark.em` on a 2-vCPU cloud VM, `-O2`:

```
fib(30) = 832040            fib time: 0.066 s   (1.6M calls)
closures sum = 5000050000   time: 0.024 s       (100k closures created and called)
```

## Limitations and ideas

No classes or maps yet. A function can have at most 256 constants (a 1-byte operand). NaN-boxing and computed-goto dispatch would be the next performance steps.

## Acknowledgements

The overall architecture (single-pass compiler, upvalue design, mark-sweep GC) follows the approach Robert Nystrom describes in *Crafting Interpreters*. The syntax, list type, `break`/`continue`, natives, error reporting and test harness are my own.

## License

MIT
