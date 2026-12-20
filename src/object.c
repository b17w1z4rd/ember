#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ember.h"

/* GC safety: any allocation can trigger a collection, so freshly created
 * objects that are not yet reachable are pushed on the VM stack first. */
static void push_tmp(Value v) { *vm.sp++ = v; }
static void pop_tmp(void) { vm.sp--; }

static Obj *allocate_object(size_t size, ObjType type) {
    Obj *o = reallocate(NULL, 0, size);
    o->type = type;
    o->marked = false;
    o->next = vm.objects;
    vm.objects = o;
    return o;
}

static uint32_t hash_string(const char *s, int n) {
    uint32_t h = 2166136261u; /* FNV-1a */
    for (int i = 0; i < n; i++) {
        h ^= (uint8_t)s[i];
        h *= 16777619u;
    }
    return h;
}

static ObjString *alloc_string(int length, uint32_t hash) {
    ObjString *s = (ObjString *)allocate_object(sizeof(ObjString) + (size_t)length + 1, OBJ_STRING);
    s->length = length;
    s->hash = hash;
    return s;
}

static ObjString *intern(ObjString *s) {
    push_tmp(OBJ_VAL(s));
    table_set(&vm.strings, s, NIL_VAL);
    pop_tmp();
    return s;
}

ObjString *copy_string(const char *chars, int length) {
    uint32_t hash = hash_string(chars, length);
    ObjString *found = table_find_string(&vm.strings, chars, length, hash);
    if (found) return found;
    ObjString *s = alloc_string(length, hash);
    memcpy(s->chars, chars, (size_t)length);
    s->chars[length] = '\0';
    return intern(s);
}

ObjString *take_concat(ObjString *a, ObjString *b) {
    int length = a->length + b->length;
    char *buf = malloc((size_t)length + 1);
    memcpy(buf, a->chars, (size_t)a->length);
    memcpy(buf + a->length, b->chars, (size_t)b->length);
    buf[length] = '\0';
    ObjString *s = copy_string(buf, length);
    free(buf);
    return s;
}

ObjFunction *new_function(void) {
    ObjFunction *f = (ObjFunction *)allocate_object(sizeof(ObjFunction), OBJ_FUNCTION);
    f->arity = 0;
    f->upvalue_count = 0;
    f->name = NULL;
    init_chunk(&f->chunk);
    return f;
}

ObjClosure *new_closure(ObjFunction *fn) {
    ObjUpvalue **ups = ALLOCATE(ObjUpvalue *, fn->upvalue_count);
    for (int i = 0; i < fn->upvalue_count; i++) ups[i] = NULL;
    ObjClosure *c = (ObjClosure *)allocate_object(sizeof(ObjClosure), OBJ_CLOSURE);
    c->function = fn;
    c->upvalues = ups;
    c->upvalue_count = fn->upvalue_count;
    return c;
}

ObjUpvalue *new_upvalue(Value *slot) {
    ObjUpvalue *u = (ObjUpvalue *)allocate_object(sizeof(ObjUpvalue), OBJ_UPVALUE);
    u->location = slot;
    u->closed = NIL_VAL;
    u->next = NULL;
    return u;
}

ObjNative *new_native(NativeFn fn, int arity, const char *name) {
    ObjNative *n = (ObjNative *)allocate_object(sizeof(ObjNative), OBJ_NATIVE);
    n->fn = fn;
    n->arity = arity;
    n->name = name;
    return n;
}

ObjList *new_list(void) {
    ObjList *l = (ObjList *)allocate_object(sizeof(ObjList), OBJ_LIST);
    init_value_array(&l->items);
    return l;
}

static void print_list(ObjList *l, int depth) {
    putchar('[');
    for (int i = 0; i < l->items.count; i++) {
        if (i) fputs(", ", stdout);
        Value v = l->items.values[i];
        if (IS_LIST(v)) {
            if (depth > 8) fputs("[...]", stdout);
            else print_list(AS_LIST(v), depth + 1);
        } else if (IS_STRING(v)) {
            printf("\"%s\"", AS_CSTRING(v));
        } else {
            print_value(v);
        }
    }
    putchar(']');
}

void print_value(Value v) {
    switch (v.type) {
    case VAL_NIL: fputs("nil", stdout); break;
    case VAL_BOOL: fputs(AS_BOOL(v) ? "true" : "false", stdout); break;
    case VAL_NUMBER: printf("%.15g", AS_NUMBER(v)); break;
    case VAL_OBJ:
        switch (OBJ_TYPE(v)) {
        case OBJ_STRING: fputs(AS_CSTRING(v), stdout); break;
        case OBJ_FUNCTION: printf("<fn %s>", AS_FUNCTION(v)->name ? AS_FUNCTION(v)->name->chars : "script"); break;
        case OBJ_CLOSURE: {
            ObjString *n = AS_CLOSURE(v)->function->name;
            printf("<fn %s>", n ? n->chars : "anonymous");
            break;
        }
        case OBJ_NATIVE: printf("<native %s>", AS_NATIVE(v)->name); break;
        case OBJ_UPVALUE: fputs("<upvalue>", stdout); break;
        case OBJ_LIST: print_list(AS_LIST(v), 0); break;
        }
    }
}

bool values_equal(Value a, Value b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case VAL_NIL: return true;
    case VAL_BOOL: return AS_BOOL(a) == AS_BOOL(b);
    case VAL_NUMBER: return AS_NUMBER(a) == AS_NUMBER(b);
    case VAL_OBJ: return AS_OBJ(a) == AS_OBJ(b); /* strings are interned */
    }
    return false;
}

const char *type_name(Value v) {
    switch (v.type) {
    case VAL_NIL: return "nil";
    case VAL_BOOL: return "bool";
    case VAL_NUMBER: return "number";
    case VAL_OBJ:
        switch (OBJ_TYPE(v)) {
        case OBJ_STRING: return "string";
        case OBJ_LIST: return "list";
        case OBJ_NATIVE:
        case OBJ_CLOSURE:
        case OBJ_FUNCTION: return "function";
        case OBJ_UPVALUE: return "upvalue";
        }
    }
    return "?";
}

void init_value_array(ValueArray *a) {
    a->count = a->capacity = 0;
    a->values = NULL;
}

void write_value_array(ValueArray *a, Value v) {
    if (a->count == a->capacity) {
        int old = a->capacity;
        a->capacity = GROW_CAPACITY(old);
        a->values = GROW_ARRAY(Value, a->values, old, a->capacity);
    }
    a->values[a->count++] = v;
}

void free_value_array(ValueArray *a) {
    FREE_ARRAY(Value, a->values, a->capacity);
    init_value_array(a);
}

void init_chunk(Chunk *c) {
    c->count = c->capacity = 0;
    c->code = NULL;
    c->lines = NULL;
    init_value_array(&c->constants);
}

void write_chunk(Chunk *c, uint8_t byte, int line) {
    if (c->count == c->capacity) {
        int old = c->capacity;
        c->capacity = GROW_CAPACITY(old);
        c->code = GROW_ARRAY(uint8_t, c->code, old, c->capacity);
        c->lines = GROW_ARRAY(int, c->lines, old, c->capacity);
    }
    c->code[c->count] = byte;
    c->lines[c->count] = line;
    c->count++;
}

int add_constant(Chunk *c, Value v) {
    push_tmp(v); /* growing the array may collect; keep v alive */
    write_value_array(&c->constants, v);
    pop_tmp();
    return c->constants.count - 1;
}

void free_chunk(Chunk *c) {
    FREE_ARRAY(uint8_t, c->code, c->capacity);
    FREE_ARRAY(int, c->lines, c->capacity);
    free_value_array(&c->constants);
    init_chunk(c);
}
