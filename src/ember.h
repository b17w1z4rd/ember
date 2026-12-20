/* ember: a small dynamically typed language with a single-pass bytecode
 * compiler, a stack-based VM, closures with upvalues, and a precise
 * mark-sweep garbage collector. */
#ifndef EMBER_H
#define EMBER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------ values */
typedef struct Obj Obj;
typedef struct ObjString ObjString;

typedef enum { VAL_NIL, VAL_BOOL, VAL_NUMBER, VAL_OBJ } ValueType;

typedef struct {
    ValueType type;
    union {
        bool boolean;
        double number;
        Obj *obj;
    } as;
} Value;

#define NIL_VAL ((Value){VAL_NIL, {.number = 0}})
#define BOOL_VAL(v) ((Value){VAL_BOOL, {.boolean = (v)}})
#define NUMBER_VAL(v) ((Value){VAL_NUMBER, {.number = (v)}})
#define OBJ_VAL(o) ((Value){VAL_OBJ, {.obj = (Obj *)(o)}})
#define IS_NIL(v) ((v).type == VAL_NIL)
#define IS_BOOL(v) ((v).type == VAL_BOOL)
#define IS_NUMBER(v) ((v).type == VAL_NUMBER)
#define IS_OBJ(v) ((v).type == VAL_OBJ)
#define AS_BOOL(v) ((v).as.boolean)
#define AS_NUMBER(v) ((v).as.number)
#define AS_OBJ(v) ((v).as.obj)

typedef struct {
    int count, capacity;
    Value *values;
} ValueArray;

/* ----------------------------------------------------------------- objects */
typedef enum { OBJ_STRING, OBJ_FUNCTION, OBJ_CLOSURE, OBJ_UPVALUE, OBJ_NATIVE, OBJ_LIST } ObjType;

struct Obj {
    ObjType type;
    bool marked;
    Obj *next;
};

struct ObjString {
    Obj obj;
    int length;
    uint32_t hash;
    char chars[]; /* flexible array: one allocation per string */
};

typedef struct {
    int count, capacity;
    uint8_t *code;
    int *lines;
    ValueArray constants;
} Chunk;

typedef struct {
    Obj obj;
    int arity;
    int upvalue_count;
    Chunk chunk;
    ObjString *name;
} ObjFunction;

typedef struct ObjUpvalue {
    Obj obj;
    Value *location; /* points into the stack while open, at `closed` after */
    Value closed;
    struct ObjUpvalue *next; /* sorted list of open upvalues */
} ObjUpvalue;

typedef struct {
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalue_count;
} ObjClosure;

typedef bool (*NativeFn)(int argc, Value *args, Value *result);

typedef struct {
    Obj obj;
    NativeFn fn;
    int arity; /* -1 = variadic */
    const char *name;
} ObjNative;

typedef struct {
    Obj obj;
    ValueArray items;
} ObjList;

#define OBJ_TYPE(v) (AS_OBJ(v)->type)
#define IS_STRING(v) (IS_OBJ(v) && OBJ_TYPE(v) == OBJ_STRING)
#define IS_LIST(v) (IS_OBJ(v) && OBJ_TYPE(v) == OBJ_LIST)
#define IS_CLOSURE(v) (IS_OBJ(v) && OBJ_TYPE(v) == OBJ_CLOSURE)
#define AS_STRING(v) ((ObjString *)AS_OBJ(v))
#define AS_CSTRING(v) (((ObjString *)AS_OBJ(v))->chars)
#define AS_FUNCTION(v) ((ObjFunction *)AS_OBJ(v))
#define AS_CLOSURE(v) ((ObjClosure *)AS_OBJ(v))
#define AS_NATIVE(v) ((ObjNative *)AS_OBJ(v))
#define AS_LIST(v) ((ObjList *)AS_OBJ(v))

/* ------------------------------------------------------------ hash table */
typedef struct {
    ObjString *key;
    Value value;
} Entry;

typedef struct {
    int count, capacity; /* count includes tombstones */
    Entry *entries;
} Table;

/* ---------------------------------------------------------------- opcodes */
typedef enum {
    OP_CONSTANT, OP_NIL, OP_TRUE, OP_FALSE, OP_POP, OP_DUP,
    OP_GET_LOCAL, OP_SET_LOCAL, OP_GET_GLOBAL, OP_DEFINE_GLOBAL, OP_SET_GLOBAL,
    OP_GET_UPVALUE, OP_SET_UPVALUE,
    OP_EQUAL, OP_GREATER, OP_LESS,
    OP_ADD, OP_SUBTRACT, OP_MULTIPLY, OP_DIVIDE, OP_MODULO, OP_NOT, OP_NEGATE,
    OP_JUMP, OP_JUMP_IF_FALSE, OP_LOOP,
    OP_CALL, OP_CLOSURE, OP_CLOSE_UPVALUE, OP_RETURN,
    OP_BUILD_LIST, OP_INDEX_GET, OP_INDEX_SET,
} OpCode;

/* --------------------------------------------------------------------- VM */
#define FRAMES_MAX 256
#define STACK_MAX (FRAMES_MAX * 256)

typedef struct {
    ObjClosure *closure;
    uint8_t *ip;
    Value *slots;
} CallFrame;

typedef struct {
    CallFrame frames[FRAMES_MAX];
    int frame_count;
    Value stack[STACK_MAX];
    Value *sp;
    Table globals;
    Table strings; /* intern table: weak references */
    ObjUpvalue *open_upvalues;
    Obj *objects;
    size_t bytes_allocated, next_gc;
    int gray_count, gray_capacity;
    Obj **gray_stack;
    bool gc_stress;
    bool gc_log;
    size_t collections;
} VM;

typedef enum { INTERPRET_OK, INTERPRET_COMPILE_ERROR, INTERPRET_RUNTIME_ERROR } InterpretResult;

extern VM vm;

/* memory.c */
void *reallocate(void *ptr, size_t old_size, size_t new_size);
#define ALLOCATE(type, n) (type *)reallocate(NULL, 0, sizeof(type) * (n))
#define FREE_ARRAY(type, p, n) reallocate(p, sizeof(type) * (n), 0)
#define GROW_CAPACITY(c) ((c) < 8 ? 8 : (c) * 2)
#define GROW_ARRAY(type, p, old, new) (type *)reallocate(p, sizeof(type) * (old), sizeof(type) * (new))
void collect_garbage(void);
void free_objects(void);
void mark_value(Value v);
void mark_object(Obj *o);
void compiler_mark_roots(void);

/* object.c */
ObjString *copy_string(const char *chars, int length);
ObjString *take_concat(ObjString *a, ObjString *b);
ObjFunction *new_function(void);
ObjClosure *new_closure(ObjFunction *fn);
ObjUpvalue *new_upvalue(Value *slot);
ObjNative *new_native(NativeFn fn, int arity, const char *name);
ObjList *new_list(void);
void print_value(Value v);
bool values_equal(Value a, Value b);
const char *type_name(Value v);
void init_value_array(ValueArray *a);
void write_value_array(ValueArray *a, Value v);
void free_value_array(ValueArray *a);
void init_chunk(Chunk *c);
void write_chunk(Chunk *c, uint8_t byte, int line);
int add_constant(Chunk *c, Value v);
void free_chunk(Chunk *c);

/* table.c */
void init_table(Table *t);
void free_table(Table *t);
bool table_get(Table *t, ObjString *key, Value *out);
bool table_set(Table *t, ObjString *key, Value v); /* true if new key */
bool table_delete(Table *t, ObjString *key);
ObjString *table_find_string(Table *t, const char *chars, int length, uint32_t hash);
void table_remove_white(Table *t);
void mark_table(Table *t);

/* compiler.c */
ObjFunction *compile(const char *source);

/* vm.c */
void init_vm(void);
void free_vm(void);
InterpretResult interpret(const char *source);
void disassemble_chunk(Chunk *c, const char *name);

#endif
