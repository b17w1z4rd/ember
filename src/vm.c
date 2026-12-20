/* Stack-based bytecode interpreter. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ember.h"

VM vm;

static void reset_stack(void) {
    vm.sp = vm.stack;
    vm.frame_count = 0;
    vm.open_upvalues = NULL;
}

static void push(Value v) { *vm.sp++ = v; }
static Value pop(void) { return *--vm.sp; }
static Value peek(int d) { return vm.sp[-1 - d]; }

static void runtime_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("runtime error: ", stderr);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    for (int i = vm.frame_count - 1; i >= 0; i--) { /* stack trace, innermost first */
        CallFrame *f = &vm.frames[i];
        ObjFunction *fn = f->closure->function;
        size_t ip = (size_t)(f->ip - fn->chunk.code - 1);
        fprintf(stderr, "  [line %d] in %s\n", fn->chunk.lines[ip], fn->name ? fn->name->chars : "script");
    }
    reset_stack();
}

/* ---------------------------------------------------------------- natives */
static char native_err[256];
#define NATIVE_FAIL(...) do { snprintf(native_err, sizeof native_err, __VA_ARGS__); return false; } while (0)

static bool n_print(int argc, Value *args, Value *out) {
    for (int i = 0; i < argc; i++) {
        if (i) putchar(' ');
        print_value(args[i]);
    }
    putchar('\n');
    *out = NIL_VAL;
    return true;
}

static bool n_clock(int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    *out = NUMBER_VAL((double)clock() / CLOCKS_PER_SEC);
    return true;
}

static bool n_len(int argc, Value *args, Value *out) {
    (void)argc;
    if (IS_STRING(args[0])) *out = NUMBER_VAL(AS_STRING(args[0])->length);
    else if (IS_LIST(args[0])) *out = NUMBER_VAL(AS_LIST(args[0])->items.count);
    else NATIVE_FAIL("len() expects a string or list, got %s", type_name(args[0]));
    return true;
}

static bool n_push(int argc, Value *args, Value *out) {
    (void)argc;
    if (!IS_LIST(args[0])) NATIVE_FAIL("push() expects a list, got %s", type_name(args[0]));
    write_value_array(&AS_LIST(args[0])->items, args[1]); /* args are still on the VM stack: GC-safe */
    *out = args[0];
    return true;
}

static bool n_pop(int argc, Value *args, Value *out) {
    (void)argc;
    if (!IS_LIST(args[0])) NATIVE_FAIL("pop() expects a list, got %s", type_name(args[0]));
    ValueArray *a = &AS_LIST(args[0])->items;
    if (a->count == 0) NATIVE_FAIL("pop() from empty list");
    *out = a->values[--a->count];
    return true;
}

static bool n_str(int argc, Value *args, Value *out) {
    (void)argc;
    char buf[64];
    Value v = args[0];
    if (IS_STRING(v)) { *out = v; return true; }
    if (IS_NUMBER(v)) snprintf(buf, sizeof buf, "%.15g", AS_NUMBER(v));
    else if (IS_BOOL(v)) snprintf(buf, sizeof buf, "%s", AS_BOOL(v) ? "true" : "false");
    else if (IS_NIL(v)) snprintf(buf, sizeof buf, "nil");
    else snprintf(buf, sizeof buf, "<%s>", type_name(v));
    *out = OBJ_VAL(copy_string(buf, (int)strlen(buf)));
    return true;
}

static bool n_type(int argc, Value *args, Value *out) {
    (void)argc;
    const char *t = type_name(args[0]);
    *out = OBJ_VAL(copy_string(t, (int)strlen(t)));
    return true;
}

static bool n_gc(int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    size_t before = vm.bytes_allocated;
    collect_garbage();
    *out = NUMBER_VAL((double)before - (double)vm.bytes_allocated);
    return true;
}

static bool n_heap(int argc, Value *args, Value *out) {
    (void)argc; (void)args;
    *out = NUMBER_VAL((double)vm.bytes_allocated);
    return true;
}

static bool n_floor(int argc, Value *args, Value *out) {
    (void)argc;
    if (!IS_NUMBER(args[0])) NATIVE_FAIL("floor() expects a number");
    *out = NUMBER_VAL(floor(AS_NUMBER(args[0])));
    return true;
}

static bool n_sqrt(int argc, Value *args, Value *out) {
    (void)argc;
    if (!IS_NUMBER(args[0])) NATIVE_FAIL("sqrt() expects a number");
    *out = NUMBER_VAL(sqrt(AS_NUMBER(args[0])));
    return true;
}

static void define_native(const char *name, NativeFn fn, int arity) {
    push(OBJ_VAL(copy_string(name, (int)strlen(name))));
    push(OBJ_VAL(new_native(fn, arity, name)));
    table_set(&vm.globals, AS_STRING(vm.sp[-2]), vm.sp[-1]);
    pop();
    pop();
}

void init_vm(void) {
    reset_stack();
    vm.objects = NULL;
    vm.bytes_allocated = 0;
    vm.next_gc = 1024 * 1024;
    vm.gray_count = vm.gray_capacity = 0;
    vm.gray_stack = NULL;
    vm.collections = 0;
    vm.gc_stress = getenv("EMBER_GC_STRESS") != NULL;
    vm.gc_log = getenv("EMBER_GC_LOG") != NULL;
    init_table(&vm.globals);
    init_table(&vm.strings);
    define_native("print", n_print, -1);
    define_native("clock", n_clock, 0);
    define_native("len", n_len, 1);
    define_native("push", n_push, 2);
    define_native("pop", n_pop, 1);
    define_native("str", n_str, 1);
    define_native("type", n_type, 1);
    define_native("gc", n_gc, 0);
    define_native("heap_bytes", n_heap, 0);
    define_native("floor", n_floor, 1);
    define_native("sqrt", n_sqrt, 1);
}

void free_vm(void) {
    free_table(&vm.globals);
    free_table(&vm.strings);
    free_objects();
}

/* ------------------------------------------------------------------ calls */
static bool call_closure(ObjClosure *c, int argc) {
    if (argc != c->function->arity) {
        runtime_error("%s() expects %d argument(s) but got %d", c->function->name ? c->function->name->chars : "fn",
                      c->function->arity, argc);
        return false;
    }
    if (vm.frame_count == FRAMES_MAX) {
        runtime_error("stack overflow");
        return false;
    }
    CallFrame *f = &vm.frames[vm.frame_count++];
    f->closure = c;
    f->ip = c->function->chunk.code;
    f->slots = vm.sp - argc - 1;
    return true;
}

static bool call_value(Value callee, int argc) {
    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
        case OBJ_CLOSURE: return call_closure(AS_CLOSURE(callee), argc);
        case OBJ_NATIVE: {
            ObjNative *n = AS_NATIVE(callee);
            if (n->arity >= 0 && argc != n->arity) {
                runtime_error("%s() expects %d argument(s) but got %d", n->name, n->arity, argc);
                return false;
            }
            Value result;
            if (!n->fn(argc, vm.sp - argc, &result)) {
                runtime_error("%s", native_err);
                return false;
            }
            vm.sp -= argc + 1;
            push(result);
            return true;
        }
        default: break;
        }
    }
    runtime_error("can only call functions, not %s", type_name(callee));
    return false;
}

static ObjUpvalue *capture_upvalue(Value *local) {
    ObjUpvalue *prev = NULL, *u = vm.open_upvalues;
    while (u && u->location > local) { /* list is sorted by stack slot, top first */
        prev = u;
        u = u->next;
    }
    if (u && u->location == local) return u; /* share: closures see each other's writes */
    ObjUpvalue *created = new_upvalue(local);
    created->next = u;
    if (prev) prev->next = created; else vm.open_upvalues = created;
    return created;
}

static void close_upvalues(Value *last) {
    while (vm.open_upvalues && vm.open_upvalues->location >= last) {
        ObjUpvalue *u = vm.open_upvalues;
        u->closed = *u->location;
        u->location = &u->closed;
        vm.open_upvalues = u->next;
    }
}

static bool is_falsey(Value v) { return IS_NIL(v) || (IS_BOOL(v) && !AS_BOOL(v)); }

static bool list_index(Value list, Value idx, int *out) {
    if (!IS_NUMBER(idx) || AS_NUMBER(idx) != floor(AS_NUMBER(idx))) {
        runtime_error("list index must be an integer");
        return false;
    }
    int n = AS_LIST(list)->items.count;
    int i = (int)AS_NUMBER(idx);
    if (i < 0) i += n; /* negative indices count from the end */
    if (i < 0 || i >= n) {
        runtime_error("list index %d out of range (len %d)", (int)AS_NUMBER(idx), n);
        return false;
    }
    *out = i;
    return true;
}

/* -------------------------------------------------------------- dispatch */
static InterpretResult run(void) {
    CallFrame *frame = &vm.frames[vm.frame_count - 1];
    register uint8_t *ip = frame->ip;
#define READ_BYTE() (*ip++)
#define READ_SHORT() (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING() AS_STRING(READ_CONSTANT())
#define SAVE_IP() (frame->ip = ip)
#define LOAD_FRAME() (frame = &vm.frames[vm.frame_count - 1], ip = frame->ip)
#define ERROR(...) do { SAVE_IP(); runtime_error(__VA_ARGS__); return INTERPRET_RUNTIME_ERROR; } while (0)
#define BINARY_NUM(wrap, op)                                                             \
    do {                                                                                 \
        if (!IS_NUMBER(peek(0)) || !IS_NUMBER(peek(1)))                                  \
            ERROR("operands must be numbers (got %s and %s)", type_name(peek(1)), type_name(peek(0))); \
        double b = AS_NUMBER(pop());                                                     \
        double a = AS_NUMBER(pop());                                                     \
        push(wrap(a op b));                                                              \
    } while (0)

    for (;;) {
        uint8_t op = READ_BYTE();
        switch (op) {
        case OP_CONSTANT: push(READ_CONSTANT()); break;
        case OP_NIL: push(NIL_VAL); break;
        case OP_TRUE: push(BOOL_VAL(true)); break;
        case OP_FALSE: push(BOOL_VAL(false)); break;
        case OP_POP: pop(); break;
        case OP_DUP: push(peek(0)); break;
        case OP_GET_LOCAL: push(frame->slots[READ_BYTE()]); break;
        case OP_SET_LOCAL: frame->slots[READ_BYTE()] = peek(0); break;
        case OP_GET_GLOBAL: {
            ObjString *name = READ_STRING();
            Value v;
            if (!table_get(&vm.globals, name, &v)) ERROR("undefined variable '%s'", name->chars);
            push(v);
            break;
        }
        case OP_DEFINE_GLOBAL: {
            ObjString *name = READ_STRING();
            table_set(&vm.globals, name, peek(0));
            pop();
            break;
        }
        case OP_SET_GLOBAL: {
            ObjString *name = READ_STRING();
            if (table_set(&vm.globals, name, peek(0))) {
                table_delete(&vm.globals, name);
                ERROR("undefined variable '%s'", name->chars);
            }
            break;
        }
        case OP_GET_UPVALUE: push(*frame->closure->upvalues[READ_BYTE()]->location); break;
        case OP_SET_UPVALUE: *frame->closure->upvalues[READ_BYTE()]->location = peek(0); break;
        case OP_EQUAL: {
            Value b = pop(), a = pop();
            push(BOOL_VAL(values_equal(a, b)));
            break;
        }
        case OP_GREATER:
            if (IS_STRING(peek(0)) && IS_STRING(peek(1))) {
                Value b = pop(), a = pop();
                push(BOOL_VAL(strcmp(AS_CSTRING(a), AS_CSTRING(b)) > 0));
            } else BINARY_NUM(BOOL_VAL, >);
            break;
        case OP_LESS:
            if (IS_STRING(peek(0)) && IS_STRING(peek(1))) {
                Value b = pop(), a = pop();
                push(BOOL_VAL(strcmp(AS_CSTRING(a), AS_CSTRING(b)) < 0));
            } else BINARY_NUM(BOOL_VAL, <);
            break;
        case OP_ADD:
            if (IS_STRING(peek(0)) && IS_STRING(peek(1))) {
                SAVE_IP();
                ObjString *r = take_concat(AS_STRING(peek(1)), AS_STRING(peek(0))); /* operands stay rooted */
                vm.sp -= 2;
                push(OBJ_VAL(r));
            } else if (IS_LIST(peek(0)) && IS_LIST(peek(1))) {
                SAVE_IP();
                ObjList *r = new_list();
                push(OBJ_VAL(r));
                ObjList *a = AS_LIST(peek(2)), *b = AS_LIST(peek(1));
                for (int i = 0; i < a->items.count; i++) write_value_array(&r->items, a->items.values[i]);
                for (int i = 0; i < b->items.count; i++) write_value_array(&r->items, b->items.values[i]);
                vm.sp -= 3;
                push(OBJ_VAL(r));
            } else if (IS_NUMBER(peek(0)) && IS_NUMBER(peek(1))) {
                double b = AS_NUMBER(pop()), a = AS_NUMBER(pop());
                push(NUMBER_VAL(a + b));
            } else {
                ERROR("cannot add %s and %s", type_name(peek(1)), type_name(peek(0)));
            }
            break;
        case OP_SUBTRACT: BINARY_NUM(NUMBER_VAL, -); break;
        case OP_MULTIPLY: BINARY_NUM(NUMBER_VAL, *); break;
        case OP_DIVIDE: BINARY_NUM(NUMBER_VAL, /); break;
        case OP_MODULO: {
            if (!IS_NUMBER(peek(0)) || !IS_NUMBER(peek(1))) ERROR("operands must be numbers");
            double b = AS_NUMBER(pop()), a = AS_NUMBER(pop());
            push(NUMBER_VAL(fmod(a, b)));
            break;
        }
        case OP_NOT: push(BOOL_VAL(is_falsey(pop()))); break;
        case OP_NEGATE:
            if (!IS_NUMBER(peek(0))) ERROR("operand must be a number");
            push(NUMBER_VAL(-AS_NUMBER(pop())));
            break;
        case OP_JUMP: {
            uint16_t off = READ_SHORT();
            ip += off;
            break;
        }
        case OP_JUMP_IF_FALSE: {
            uint16_t off = READ_SHORT();
            if (is_falsey(peek(0))) ip += off;
            break;
        }
        case OP_LOOP: {
            uint16_t off = READ_SHORT();
            ip -= off;
            break;
        }
        case OP_CALL: {
            int argc = READ_BYTE();
            SAVE_IP();
            if (!call_value(peek(argc), argc)) return INTERPRET_RUNTIME_ERROR;
            LOAD_FRAME();
            break;
        }
        case OP_CLOSURE: {
            ObjFunction *fn = AS_FUNCTION(READ_CONSTANT());
            SAVE_IP();
            ObjClosure *c = new_closure(fn);
            push(OBJ_VAL(c));
            for (int i = 0; i < c->upvalue_count; i++) {
                uint8_t is_local = READ_BYTE(), index = READ_BYTE();
                c->upvalues[i] = is_local ? capture_upvalue(frame->slots + index) : frame->closure->upvalues[index];
            }
            break;
        }
        case OP_CLOSE_UPVALUE:
            close_upvalues(vm.sp - 1);
            pop();
            break;
        case OP_RETURN: {
            Value result = pop();
            close_upvalues(frame->slots);
            vm.frame_count--;
            if (vm.frame_count == 0) {
                pop();
                return INTERPRET_OK;
            }
            vm.sp = frame->slots;
            push(result);
            LOAD_FRAME();
            break;
        }
        case OP_BUILD_LIST: {
            int n = READ_BYTE();
            SAVE_IP();
            ObjList *l = new_list();
            push(OBJ_VAL(l)); /* root while the items array grows */
            for (int i = n; i > 0; i--) write_value_array(&l->items, peek(i));
            vm.sp -= n + 1;
            push(OBJ_VAL(l));
            break;
        }
        case OP_INDEX_GET: {
            Value idx = peek(0), target = peek(1);
            SAVE_IP();
            if (IS_LIST(target)) {
                int i;
                if (!list_index(target, idx, &i)) return INTERPRET_RUNTIME_ERROR;
                Value v = AS_LIST(target)->items.values[i];
                vm.sp -= 2;
                push(v);
            } else if (IS_STRING(target)) {
                ObjString *s = AS_STRING(target);
                if (!IS_NUMBER(idx)) ERROR("string index must be a number");
                int i = (int)AS_NUMBER(idx);
                if (i < 0) i += s->length;
                if (i < 0 || i >= s->length) ERROR("string index %d out of range", (int)AS_NUMBER(idx));
                ObjString *ch = copy_string(s->chars + i, 1);
                vm.sp -= 2;
                push(OBJ_VAL(ch));
            } else {
                ERROR("cannot index into %s", type_name(target));
            }
            break;
        }
        case OP_INDEX_SET: {
            Value v = peek(0), idx = peek(1), target = peek(2);
            SAVE_IP();
            if (!IS_LIST(target)) ERROR("cannot assign into %s", type_name(target));
            int i;
            if (!list_index(target, idx, &i)) return INTERPRET_RUNTIME_ERROR;
            AS_LIST(target)->items.values[i] = v;
            vm.sp -= 3;
            push(v);
            break;
        }
        default: ERROR("unknown opcode %d", op);
        }
    }
#undef READ_BYTE
#undef READ_SHORT
#undef READ_CONSTANT
#undef READ_STRING
#undef BINARY_NUM
}

InterpretResult interpret(const char *source) {
    ObjFunction *fn = compile(source);
    if (!fn) return INTERPRET_COMPILE_ERROR;
    push(OBJ_VAL(fn));
    ObjClosure *c = new_closure(fn);
    pop();
    push(OBJ_VAL(c));
    if (!call_closure(c, 0)) return INTERPRET_RUNTIME_ERROR;
    return run();
}

/* ------------------------------------------------------------ disassembler */
static const char *op_names[] = {
    "CONSTANT", "NIL", "TRUE", "FALSE", "POP", "DUP", "GET_LOCAL", "SET_LOCAL", "GET_GLOBAL", "DEFINE_GLOBAL",
    "SET_GLOBAL", "GET_UPVALUE", "SET_UPVALUE", "EQUAL", "GREATER", "LESS", "ADD", "SUBTRACT", "MULTIPLY",
    "DIVIDE", "MODULO", "NOT", "NEGATE", "JUMP", "JUMP_IF_FALSE", "LOOP", "CALL", "CLOSURE", "CLOSE_UPVALUE",
    "RETURN", "BUILD_LIST", "INDEX_GET", "INDEX_SET",
};

void disassemble_chunk(Chunk *c, const char *name) {
    fprintf(stderr, "== %s ==\n", name);
    for (int off = 0; off < c->count;) {
        uint8_t op = c->code[off];
        fprintf(stderr, "%04d %4d  %-16s", off, c->lines[off], op < sizeof op_names / sizeof *op_names ? op_names[op] : "?");
        switch (op) {
        case OP_CONSTANT: case OP_GET_GLOBAL: case OP_SET_GLOBAL: case OP_DEFINE_GLOBAL:
            fprintf(stderr, "%4d '", c->code[off + 1]);
            { FILE *saved = stdout; stdout = stderr; print_value(c->constants.values[c->code[off + 1]]); stdout = saved; }
            fputc('\'', stderr);
            off += 2;
            break;
        case OP_GET_LOCAL: case OP_SET_LOCAL: case OP_GET_UPVALUE: case OP_SET_UPVALUE: case OP_CALL: case OP_BUILD_LIST:
            fprintf(stderr, "%4d", c->code[off + 1]);
            off += 2;
            break;
        case OP_JUMP: case OP_JUMP_IF_FALSE: case OP_LOOP: {
            int j = (c->code[off + 1] << 8) | c->code[off + 2];
            fprintf(stderr, "%4d -> %d", off, op == OP_LOOP ? off + 3 - j : off + 3 + j);
            off += 3;
            break;
        }
        case OP_CLOSURE: {
            ObjFunction *fn = AS_FUNCTION(c->constants.values[c->code[off + 1]]);
            fprintf(stderr, "%4d <fn %s>", c->code[off + 1], fn->name ? fn->name->chars : "anonymous");
            off += 2 + 2 * fn->upvalue_count;
            break;
        }
        default: off += 1;
        }
        fputc('\n', stderr);
    }
}
