/* Open-addressing hash table with linear probing and tombstones. Keys are
 * interned strings, so key comparison is pointer equality. */
#include <string.h>

#include "ember.h"

#define TABLE_MAX_LOAD 0.75

void init_table(Table *t) {
    t->count = t->capacity = 0;
    t->entries = NULL;
}

void free_table(Table *t) {
    FREE_ARRAY(Entry, t->entries, t->capacity);
    init_table(t);
}

static Entry *find_entry(Entry *entries, int capacity, ObjString *key) {
    uint32_t i = key->hash & (uint32_t)(capacity - 1); /* capacity is a power of two */
    Entry *tombstone = NULL;
    for (;;) {
        Entry *e = &entries[i];
        if (e->key == NULL) {
            if (IS_NIL(e->value)) return tombstone ? tombstone : e; /* truly empty */
            if (!tombstone) tombstone = e;
        } else if (e->key == key) {
            return e;
        }
        i = (i + 1) & (uint32_t)(capacity - 1);
    }
}

static void adjust_capacity(Table *t, int capacity) {
    Entry *entries = ALLOCATE(Entry, capacity);
    for (int i = 0; i < capacity; i++) {
        entries[i].key = NULL;
        entries[i].value = NIL_VAL;
    }
    t->count = 0;
    for (int i = 0; i < t->capacity; i++) {
        Entry *src = &t->entries[i];
        if (!src->key) continue; /* drop tombstones while rehashing */
        Entry *dst = find_entry(entries, capacity, src->key);
        dst->key = src->key;
        dst->value = src->value;
        t->count++;
    }
    FREE_ARRAY(Entry, t->entries, t->capacity);
    t->entries = entries;
    t->capacity = capacity;
}

bool table_get(Table *t, ObjString *key, Value *out) {
    if (t->count == 0) return false;
    Entry *e = find_entry(t->entries, t->capacity, key);
    if (!e->key) return false;
    *out = e->value;
    return true;
}

bool table_set(Table *t, ObjString *key, Value v) {
    if (t->count + 1 > t->capacity * TABLE_MAX_LOAD) adjust_capacity(t, GROW_CAPACITY(t->capacity));
    Entry *e = find_entry(t->entries, t->capacity, key);
    bool is_new = e->key == NULL;
    if (is_new && IS_NIL(e->value)) t->count++; /* reusing a tombstone keeps count */
    e->key = key;
    e->value = v;
    return is_new;
}

bool table_delete(Table *t, ObjString *key) {
    if (t->count == 0) return false;
    Entry *e = find_entry(t->entries, t->capacity, key);
    if (!e->key) return false;
    e->key = NULL;
    e->value = BOOL_VAL(true); /* tombstone */
    return true;
}

ObjString *table_find_string(Table *t, const char *chars, int length, uint32_t hash) {
    if (t->count == 0) return NULL;
    uint32_t i = hash & (uint32_t)(t->capacity - 1);
    for (;;) {
        Entry *e = &t->entries[i];
        if (!e->key) {
            if (IS_NIL(e->value)) return NULL;
        } else if (e->key->length == length && e->key->hash == hash && memcmp(e->key->chars, chars, (size_t)length) == 0) {
            return e->key;
        }
        i = (i + 1) & (uint32_t)(t->capacity - 1);
    }
}

/* The intern table holds weak references: drop strings about to be swept. */
void table_remove_white(Table *t) {
    for (int i = 0; i < t->capacity; i++) {
        Entry *e = &t->entries[i];
        if (e->key && !e->key->obj.marked) table_delete(t, e->key);
    }
}

void mark_table(Table *t) {
    for (int i = 0; i < t->capacity; i++) {
        Entry *e = &t->entries[i];
        mark_object((Obj *)e->key);
        mark_value(e->value);
    }
}
