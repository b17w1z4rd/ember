/* Precise, stop-the-world tri-colour mark-sweep collector.
 *
 * white = unmarked, gray = marked but children not yet traced (on the gray
 * stack), black = marked and traced. Roots: the value stack, call frames,
 * open upvalues, globals and functions still being compiled. The string
 * intern table is weak. Collection is triggered when bytes_allocated
 * crosses next_gc, which is then set to twice the surviving heap. */
#include <stdio.h>
#include <stdlib.h>

#include "ember.h"

#define GC_HEAP_GROW_FACTOR 2

void *reallocate(void *ptr, size_t old_size, size_t new_size) {
    vm.bytes_allocated += new_size;
    vm.bytes_allocated -= old_size;
    if (new_size > old_size) {
        if (vm.gc_stress || vm.bytes_allocated > vm.next_gc) collect_garbage();
    }
    if (new_size == 0) {
        free(ptr);
        return NULL;
    }
    void *r = realloc(ptr, new_size);
    if (!r) {
        fprintf(stderr, "ember: out of memory\n");
        exit(74);
    }
    return r;
}

void mark_object(Obj *o) {
    if (!o || o->marked) return;
    o->marked = true;
    if (vm.gray_count == vm.gray_capacity) {
        vm.gray_capacity = GROW_CAPACITY(vm.gray_capacity);
        /* plain realloc: the gray stack must not recursively trigger GC */
        Obj **g = realloc(vm.gray_stack, sizeof(Obj *) * (size_t)vm.gray_capacity);
        if (!g) exit(74);
        vm.gray_stack = g;
    }
    vm.gray_stack[vm.gray_count++] = o;
}

void mark_value(Value v) {
    if (IS_OBJ(v)) mark_object(AS_OBJ(v));
}

static void mark_array(ValueArray *a) {
    for (int i = 0; i < a->count; i++) mark_value(a->values[i]);
}

static void blacken(Obj *o) {
    switch (o->type) {
    case OBJ_CLOSURE: {
        ObjClosure *c = (ObjClosure *)o;
        mark_object((Obj *)c->function);
        for (int i = 0; i < c->upvalue_count; i++) mark_object((Obj *)c->upvalues[i]);
        break;
    }
    case OBJ_FUNCTION: {
        ObjFunction *f = (ObjFunction *)o;
        mark_object((Obj *)f->name);
        mark_array(&f->chunk.constants);
        break;
    }
    case OBJ_UPVALUE: mark_value(((ObjUpvalue *)o)->closed); break;
    case OBJ_LIST: mark_array(&((ObjList *)o)->items); break;
    case OBJ_NATIVE:
    case OBJ_STRING: break;
    }
}

static void free_object(Obj *o) {
    switch (o->type) {
    case OBJ_STRING: {
        ObjString *s = (ObjString *)o;
        reallocate(o, sizeof(ObjString) + (size_t)s->length + 1, 0);
        break;
    }
    case OBJ_FUNCTION: {
        ObjFunction *f = (ObjFunction *)o;
        free_chunk(&f->chunk);
        reallocate(o, sizeof(ObjFunction), 0);
        break;
    }
    case OBJ_CLOSURE: {
        ObjClosure *c = (ObjClosure *)o;
        FREE_ARRAY(ObjUpvalue *, c->upvalues, c->upvalue_count);
        reallocate(o, sizeof(ObjClosure), 0);
        break;
    }
    case OBJ_UPVALUE: reallocate(o, sizeof(ObjUpvalue), 0); break;
    case OBJ_NATIVE: reallocate(o, sizeof(ObjNative), 0); break;
    case OBJ_LIST:
        free_value_array(&((ObjList *)o)->items);
        reallocate(o, sizeof(ObjList), 0);
        break;
    }
}

static void mark_roots(void) {
    for (Value *v = vm.stack; v < vm.sp; v++) mark_value(*v);
    for (int i = 0; i < vm.frame_count; i++) mark_object((Obj *)vm.frames[i].closure);
    for (ObjUpvalue *u = vm.open_upvalues; u; u = u->next) mark_object((Obj *)u);
    mark_table(&vm.globals);
    compiler_mark_roots();
}

static void trace_references(void) {
    while (vm.gray_count > 0) blacken(vm.gray_stack[--vm.gray_count]);
}

static void sweep(void) {
    Obj *prev = NULL, *o = vm.objects;
    while (o) {
        if (o->marked) {
            o->marked = false;
            prev = o;
            o = o->next;
        } else {
            Obj *dead = o;
            o = o->next;
            if (prev) prev->next = o; else vm.objects = o;
            free_object(dead);
        }
    }
}

void collect_garbage(void) {
    size_t before = vm.bytes_allocated;
    mark_roots();
    trace_references();
    table_remove_white(&vm.strings);
    sweep();
    vm.next_gc = vm.bytes_allocated * GC_HEAP_GROW_FACTOR;
    if (vm.next_gc < 1024 * 1024) vm.next_gc = 1024 * 1024;
    vm.collections++;
    if (vm.gc_log)
        fprintf(stderr, "[gc] collected %zu bytes (from %zu to %zu) next at %zu\n", before - vm.bytes_allocated,
                before, vm.bytes_allocated, vm.next_gc);
}

void free_objects(void) {
    Obj *o = vm.objects;
    while (o) {
        Obj *next = o->next;
        free_object(o);
        o = next;
    }
    vm.objects = NULL;
    free(vm.gray_stack);
    vm.gray_stack = NULL;
    vm.gray_count = vm.gray_capacity = 0;
}
