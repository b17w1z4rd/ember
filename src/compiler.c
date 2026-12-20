/* Single-pass compiler: a hand-written scanner feeds a Pratt parser that
 * emits bytecode directly (no AST). Locals live in stack slots resolved at
 * compile time; captured variables become upvalues. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ember.h"

/* ================================================================ scanner */
typedef enum {
    T_LPAREN, T_RPAREN, T_LBRACE, T_RBRACE, T_LBRACKET, T_RBRACKET, T_COMMA, T_DOT, T_MINUS, T_PLUS,
    T_SEMICOLON, T_SLASH, T_STAR, T_PERCENT,
    T_BANG, T_BANG_EQUAL, T_EQUAL, T_EQUAL_EQUAL, T_GREATER, T_GREATER_EQUAL, T_LESS, T_LESS_EQUAL,
    T_IDENTIFIER, T_STRING, T_NUMBER,
    T_AND, T_OR, T_ELSE, T_FALSE, T_FOR, T_FN, T_IF, T_NIL, T_RETURN, T_TRUE, T_LET, T_WHILE,
    T_BREAK, T_CONTINUE,
    T_ERROR, T_EOF
} TokenType;

typedef struct {
    TokenType type;
    const char *start;
    int length;
    int line;
} Token;

static struct {
    const char *start, *current;
    int line;
} sc;

static bool at_end(void) { return *sc.current == '\0'; }
static char advance_c(void) { return *sc.current++; }
static char peek_c(void) { return *sc.current; }
static char peek_next(void) { return at_end() ? '\0' : sc.current[1]; }
static bool match_c(char c) {
    if (at_end() || *sc.current != c) return false;
    sc.current++;
    return true;
}

static Token make_token(TokenType t) { return (Token){t, sc.start, (int)(sc.current - sc.start), sc.line}; }
static Token error_token(const char *msg) { return (Token){T_ERROR, msg, (int)strlen(msg), sc.line}; }

static void skip_ws(void) {
    for (;;) {
        char c = peek_c();
        if (c == ' ' || c == '\r' || c == '\t') advance_c();
        else if (c == '\n') { sc.line++; advance_c(); }
        else if (c == '/' && peek_next() == '/') { while (peek_c() != '\n' && !at_end()) advance_c(); }
        else return;
    }
}

static TokenType keyword(void) {
    static const struct { const char *kw; TokenType t; } kws[] = {
        {"and", T_AND}, {"or", T_OR}, {"else", T_ELSE}, {"false", T_FALSE}, {"for", T_FOR}, {"fn", T_FN},
        {"if", T_IF}, {"nil", T_NIL}, {"return", T_RETURN}, {"true", T_TRUE}, {"let", T_LET},
        {"while", T_WHILE}, {"break", T_BREAK}, {"continue", T_CONTINUE},
    };
    int len = (int)(sc.current - sc.start);
    for (size_t i = 0; i < sizeof kws / sizeof kws[0]; i++)
        if ((int)strlen(kws[i].kw) == len && memcmp(sc.start, kws[i].kw, (size_t)len) == 0) return kws[i].t;
    return T_IDENTIFIER;
}

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static Token scan_token(void) {
    skip_ws();
    sc.start = sc.current;
    if (at_end()) return make_token(T_EOF);
    char c = advance_c();
    if (is_alpha(c)) {
        while (is_alpha(peek_c()) || is_digit(peek_c())) advance_c();
        return make_token(keyword());
    }
    if (is_digit(c)) {
        while (is_digit(peek_c())) advance_c();
        if (peek_c() == '.' && is_digit(peek_next())) {
            advance_c();
            while (is_digit(peek_c())) advance_c();
        }
        return make_token(T_NUMBER);
    }
    switch (c) {
    case '(': return make_token(T_LPAREN);
    case ')': return make_token(T_RPAREN);
    case '{': return make_token(T_LBRACE);
    case '}': return make_token(T_RBRACE);
    case '[': return make_token(T_LBRACKET);
    case ']': return make_token(T_RBRACKET);
    case ',': return make_token(T_COMMA);
    case '.': return make_token(T_DOT);
    case '-': return make_token(T_MINUS);
    case '+': return make_token(T_PLUS);
    case ';': return make_token(T_SEMICOLON);
    case '/': return make_token(T_SLASH);
    case '*': return make_token(T_STAR);
    case '%': return make_token(T_PERCENT);
    case '!': return make_token(match_c('=') ? T_BANG_EQUAL : T_BANG);
    case '=': return make_token(match_c('=') ? T_EQUAL_EQUAL : T_EQUAL);
    case '<': return make_token(match_c('=') ? T_LESS_EQUAL : T_LESS);
    case '>': return make_token(match_c('=') ? T_GREATER_EQUAL : T_GREATER);
    case '"':
        while (peek_c() != '"' && !at_end()) {
            if (peek_c() == '\n') sc.line++;
            if (peek_c() == '\\' && peek_next() != '\0') advance_c();
            advance_c();
        }
        if (at_end()) return error_token("Unterminated string.");
        advance_c();
        return make_token(T_STRING);
    }
    return error_token("Unexpected character.");
}

/* =============================================================== compiler */
typedef struct {
    Token current, previous;
    bool had_error, panic;
} Parser;

typedef enum {
    PREC_NONE, PREC_ASSIGNMENT, PREC_OR, PREC_AND, PREC_EQUALITY, PREC_COMPARISON,
    PREC_TERM, PREC_FACTOR, PREC_UNARY, PREC_CALL, PREC_PRIMARY
} Precedence;

typedef void (*ParseFn)(bool can_assign);
typedef struct {
    ParseFn prefix, infix;
    Precedence prec;
} ParseRule;

typedef struct {
    Token name;
    int depth;
    bool captured;
} Local;

typedef struct {
    uint8_t index;
    bool is_local;
} UpvalueRef;

typedef struct Loop {
    int continue_target;
    int scope_depth;
    int breaks[64];
    int break_count;
    struct Loop *enclosing;
} Loop;

typedef enum { FN_FUNCTION, FN_SCRIPT } FunctionKind;

typedef struct Compiler {
    struct Compiler *enclosing;
    ObjFunction *function;
    FunctionKind kind;
    Local locals[256];
    int local_count;
    UpvalueRef upvalues[256];
    int scope_depth;
    Loop *loop;
} Compiler;

static Parser parser;
static Compiler *current = NULL;

static Chunk *chunk(void) { return &current->function->chunk; }

static void error_at(Token *t, const char *msg) {
    if (parser.panic) return;
    parser.panic = true;
    fprintf(stderr, "[line %d] Error", t->line);
    if (t->type == T_EOF) fprintf(stderr, " at end");
    else if (t->type != T_ERROR) fprintf(stderr, " at '%.*s'", t->length, t->start);
    fprintf(stderr, ": %s\n", msg);
    parser.had_error = true;
}
static void error(const char *msg) { error_at(&parser.previous, msg); }

static void advance(void) {
    parser.previous = parser.current;
    for (;;) {
        parser.current = scan_token();
        if (parser.current.type != T_ERROR) break;
        error_at(&parser.current, parser.current.start);
    }
}

static void consume(TokenType t, const char *msg) {
    if (parser.current.type == t) { advance(); return; }
    error_at(&parser.current, msg);
}
static bool check(TokenType t) { return parser.current.type == t; }
static bool match(TokenType t) {
    if (!check(t)) return false;
    advance();
    return true;
}

static void emit(uint8_t b) { write_chunk(chunk(), b, parser.previous.line); }
static void emit2(uint8_t a, uint8_t b) { emit(a); emit(b); }

static void emit_loop(int target) {
    emit(OP_LOOP);
    int offset = chunk()->count - target + 2;
    if (offset > UINT16_MAX) error("Loop body too large.");
    emit((offset >> 8) & 0xff);
    emit(offset & 0xff);
}

static int emit_jump(uint8_t op) {
    emit(op);
    emit(0xff);
    emit(0xff);
    return chunk()->count - 2;
}

static void patch_jump(int at) {
    int jump = chunk()->count - at - 2;
    if (jump > UINT16_MAX) error("Too much code to jump over.");
    chunk()->code[at] = (jump >> 8) & 0xff;
    chunk()->code[at + 1] = jump & 0xff;
}

static uint8_t make_constant(Value v) {
    int c = add_constant(chunk(), v);
    if (c > UINT8_MAX) {
        error("Too many constants in one function.");
        return 0;
    }
    return (uint8_t)c;
}
static void emit_constant(Value v) { emit2(OP_CONSTANT, make_constant(v)); }

static void init_compiler(Compiler *c, FunctionKind kind) {
    c->enclosing = current;
    c->function = NULL;
    c->kind = kind;
    c->local_count = 0;
    c->scope_depth = 0;
    c->loop = NULL;
    c->function = new_function();
    current = c;
    if (kind != FN_SCRIPT && parser.previous.type == T_IDENTIFIER)
        current->function->name = copy_string(parser.previous.start, parser.previous.length);
    Local *slot0 = &current->locals[current->local_count++]; /* callee slot */
    slot0->depth = 0;
    slot0->captured = false;
    slot0->name.start = "";
    slot0->name.length = 0;
}

static ObjFunction *end_compiler(void) {
    emit2(OP_NIL, OP_RETURN);
    ObjFunction *f = current->function;
    if (getenv("EMBER_DISASSEMBLE") && !parser.had_error)
        disassemble_chunk(&f->chunk, f->name ? f->name->chars : "<script>");
    current = current->enclosing;
    return f;
}

static void begin_scope(void) { current->scope_depth++; }

static void end_scope(void) {
    current->scope_depth--;
    while (current->local_count > 0 && current->locals[current->local_count - 1].depth > current->scope_depth) {
        emit(current->locals[current->local_count - 1].captured ? OP_CLOSE_UPVALUE : OP_POP);
        current->local_count--;
    }
}

static void expression(void);
static void statement(void);
static void declaration(void);
static ParseRule *get_rule(TokenType t);
static void parse_precedence(Precedence p);

static uint8_t identifier_constant(Token *name) {
    return make_constant(OBJ_VAL(copy_string(name->start, name->length)));
}

static bool ident_eq(Token *a, Token *b) { return a->length == b->length && memcmp(a->start, b->start, (size_t)a->length) == 0; }

static int resolve_local(Compiler *c, Token *name) {
    for (int i = c->local_count - 1; i >= 0; i--) {
        Local *l = &c->locals[i];
        if (ident_eq(name, &l->name)) {
            if (l->depth == -1) error("Can't read local variable in its own initializer.");
            return i;
        }
    }
    return -1;
}

static int add_upvalue(Compiler *c, uint8_t index, bool is_local) {
    int n = c->function->upvalue_count;
    for (int i = 0; i < n; i++)
        if (c->upvalues[i].index == index && c->upvalues[i].is_local == is_local) return i;
    if (n == 256) {
        error("Too many closure variables in function.");
        return 0;
    }
    c->upvalues[n].is_local = is_local;
    c->upvalues[n].index = index;
    return c->function->upvalue_count++;
}

static int resolve_upvalue(Compiler *c, Token *name) {
    if (!c->enclosing) return -1;
    int local = resolve_local(c->enclosing, name);
    if (local != -1) {
        c->enclosing->locals[local].captured = true;
        return add_upvalue(c, (uint8_t)local, true);
    }
    int up = resolve_upvalue(c->enclosing, name);
    if (up != -1) return add_upvalue(c, (uint8_t)up, false);
    return -1;
}

static void add_local(Token name) {
    if (current->local_count == 256) {
        error("Too many local variables in function.");
        return;
    }
    Local *l = &current->locals[current->local_count++];
    l->name = name;
    l->depth = -1; /* declared but not yet initialised */
    l->captured = false;
}

static void declare_variable(void) {
    if (current->scope_depth == 0) return;
    Token *name = &parser.previous;
    for (int i = current->local_count - 1; i >= 0; i--) {
        Local *l = &current->locals[i];
        if (l->depth != -1 && l->depth < current->scope_depth) break;
        if (ident_eq(name, &l->name)) error("Already a variable with this name in this scope.");
    }
    add_local(*name);
}

static uint8_t parse_variable(const char *msg) {
    consume(T_IDENTIFIER, msg);
    declare_variable();
    if (current->scope_depth > 0) return 0;
    return identifier_constant(&parser.previous);
}

static void mark_initialized(void) {
    if (current->scope_depth == 0) return;
    current->locals[current->local_count - 1].depth = current->scope_depth;
}

static void define_variable(uint8_t global) {
    if (current->scope_depth > 0) {
        mark_initialized();
        return;
    }
    emit2(OP_DEFINE_GLOBAL, global);
}

static uint8_t argument_list(TokenType close) {
    uint8_t argc = 0;
    if (!check(close)) {
        do {
            if (check(close)) break; /* trailing comma */
            expression();
            if (argc == 255) error("Can't have more than 255 arguments.");
            argc++;
        } while (match(T_COMMA));
    }
    consume(close, close == T_RPAREN ? "Expect ')' after arguments." : "Expect ']' after list elements.");
    return argc;
}

/* ------------------------------------------------------- expression rules */
static void number(bool can_assign) {
    (void)can_assign;
    emit_constant(NUMBER_VAL(strtod(parser.previous.start, NULL)));
}

static void string(bool can_assign) {
    (void)can_assign;
    const char *s = parser.previous.start + 1;
    int n = parser.previous.length - 2;
    char *buf = malloc((size_t)n + 1);
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) {
            char e = s[++i];
            buf[o++] = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? '\0' : e;
        } else {
            buf[o++] = s[i];
        }
    }
    emit_constant(OBJ_VAL(copy_string(buf, o)));
    free(buf);
}

static void literal(bool can_assign) {
    (void)can_assign;
    switch (parser.previous.type) {
    case T_FALSE: emit(OP_FALSE); break;
    case T_TRUE: emit(OP_TRUE); break;
    case T_NIL: emit(OP_NIL); break;
    default: return;
    }
}

static void grouping(bool can_assign) {
    (void)can_assign;
    expression();
    consume(T_RPAREN, "Expect ')' after expression.");
}

static void list_literal(bool can_assign) {
    (void)can_assign;
    uint8_t n = argument_list(T_RBRACKET);
    emit2(OP_BUILD_LIST, n);
}

static void named_variable(Token name, bool can_assign) {
    uint8_t get, set;
    int arg = resolve_local(current, &name);
    if (arg != -1) {
        get = OP_GET_LOCAL;
        set = OP_SET_LOCAL;
    } else if ((arg = resolve_upvalue(current, &name)) != -1) {
        get = OP_GET_UPVALUE;
        set = OP_SET_UPVALUE;
    } else {
        arg = identifier_constant(&name);
        get = OP_GET_GLOBAL;
        set = OP_SET_GLOBAL;
    }
    if (can_assign && match(T_EQUAL)) {
        expression();
        emit2(set, (uint8_t)arg);
    } else {
        emit2(get, (uint8_t)arg);
    }
}

static void variable(bool can_assign) { named_variable(parser.previous, can_assign); }

static void unary(bool can_assign) {
    (void)can_assign;
    TokenType op = parser.previous.type;
    parse_precedence(PREC_UNARY);
    emit(op == T_MINUS ? OP_NEGATE : OP_NOT);
}

static void binary(bool can_assign) {
    (void)can_assign;
    TokenType op = parser.previous.type;
    parse_precedence((Precedence)(get_rule(op)->prec + 1));
    switch (op) {
    case T_BANG_EQUAL: emit2(OP_EQUAL, OP_NOT); break;
    case T_EQUAL_EQUAL: emit(OP_EQUAL); break;
    case T_GREATER: emit(OP_GREATER); break;
    case T_GREATER_EQUAL: emit2(OP_LESS, OP_NOT); break;
    case T_LESS: emit(OP_LESS); break;
    case T_LESS_EQUAL: emit2(OP_GREATER, OP_NOT); break;
    case T_PLUS: emit(OP_ADD); break;
    case T_MINUS: emit(OP_SUBTRACT); break;
    case T_STAR: emit(OP_MULTIPLY); break;
    case T_SLASH: emit(OP_DIVIDE); break;
    case T_PERCENT: emit(OP_MODULO); break;
    default: return;
    }
}

static void and_(bool can_assign) {
    (void)can_assign;
    int end = emit_jump(OP_JUMP_IF_FALSE);
    emit(OP_POP);
    parse_precedence(PREC_AND);
    patch_jump(end);
}

static void or_(bool can_assign) {
    (void)can_assign;
    int else_jump = emit_jump(OP_JUMP_IF_FALSE);
    int end = emit_jump(OP_JUMP);
    patch_jump(else_jump);
    emit(OP_POP);
    parse_precedence(PREC_OR);
    patch_jump(end);
}

static void call(bool can_assign) {
    (void)can_assign;
    emit2(OP_CALL, argument_list(T_RPAREN));
}

static void index_(bool can_assign) {
    expression();
    consume(T_RBRACKET, "Expect ']' after index.");
    if (can_assign && match(T_EQUAL)) {
        expression();
        emit(OP_INDEX_SET);
    } else {
        emit(OP_INDEX_GET);
    }
}

static void function_body(FunctionKind kind);

static void fn_expression(bool can_assign) {
    (void)can_assign;
    function_body(FN_FUNCTION);
}

static ParseRule rules[] = {
    [T_LPAREN] = {grouping, call, PREC_CALL},
    [T_LBRACKET] = {list_literal, index_, PREC_CALL},
    [T_MINUS] = {unary, binary, PREC_TERM},
    [T_PLUS] = {NULL, binary, PREC_TERM},
    [T_SLASH] = {NULL, binary, PREC_FACTOR},
    [T_STAR] = {NULL, binary, PREC_FACTOR},
    [T_PERCENT] = {NULL, binary, PREC_FACTOR},
    [T_BANG] = {unary, NULL, PREC_NONE},
    [T_BANG_EQUAL] = {NULL, binary, PREC_EQUALITY},
    [T_EQUAL_EQUAL] = {NULL, binary, PREC_EQUALITY},
    [T_GREATER] = {NULL, binary, PREC_COMPARISON},
    [T_GREATER_EQUAL] = {NULL, binary, PREC_COMPARISON},
    [T_LESS] = {NULL, binary, PREC_COMPARISON},
    [T_LESS_EQUAL] = {NULL, binary, PREC_COMPARISON},
    [T_IDENTIFIER] = {variable, NULL, PREC_NONE},
    [T_STRING] = {string, NULL, PREC_NONE},
    [T_NUMBER] = {number, NULL, PREC_NONE},
    [T_AND] = {NULL, and_, PREC_AND},
    [T_OR] = {NULL, or_, PREC_OR},
    [T_FALSE] = {literal, NULL, PREC_NONE},
    [T_TRUE] = {literal, NULL, PREC_NONE},
    [T_NIL] = {literal, NULL, PREC_NONE},
    [T_FN] = {fn_expression, NULL, PREC_NONE},
};

static ParseRule *get_rule(TokenType t) { return &rules[t]; }

static void parse_precedence(Precedence p) {
    advance();
    ParseFn prefix = get_rule(parser.previous.type)->prefix;
    if (!prefix) {
        error("Expect expression.");
        return;
    }
    bool can_assign = p <= PREC_ASSIGNMENT;
    prefix(can_assign);
    while (p <= get_rule(parser.current.type)->prec) {
        advance();
        get_rule(parser.previous.type)->infix(can_assign);
    }
    if (can_assign && match(T_EQUAL)) error("Invalid assignment target.");
}

static void expression(void) { parse_precedence(PREC_ASSIGNMENT); }

/* ------------------------------------------------------------- statements */
static void block(void) {
    while (!check(T_RBRACE) && !check(T_EOF)) declaration();
    consume(T_RBRACE, "Expect '}' after block.");
}

static void function_body(FunctionKind kind) {
    Compiler c;
    init_compiler(&c, kind);
    begin_scope();
    consume(T_LPAREN, "Expect '(' after function name.");
    if (!check(T_RPAREN)) {
        do {
            current->function->arity++;
            if (current->function->arity > 255) error_at(&parser.current, "Can't have more than 255 parameters.");
            uint8_t p = parse_variable("Expect parameter name.");
            define_variable(p);
        } while (match(T_COMMA));
    }
    consume(T_RPAREN, "Expect ')' after parameters.");
    consume(T_LBRACE, "Expect '{' before function body.");
    block();
    ObjFunction *f = end_compiler();
    emit2(OP_CLOSURE, make_constant(OBJ_VAL(f)));
    for (int i = 0; i < f->upvalue_count; i++) {
        emit(c.upvalues[i].is_local ? 1 : 0);
        emit(c.upvalues[i].index);
    }
}

static void fn_declaration(void) {
    uint8_t global = parse_variable("Expect function name.");
    mark_initialized(); /* allow recursion */
    function_body(FN_FUNCTION);
    define_variable(global);
}

static void let_declaration(void) {
    uint8_t global = parse_variable("Expect variable name.");
    if (match(T_EQUAL)) expression();
    else emit(OP_NIL);
    consume(T_SEMICOLON, "Expect ';' after variable declaration.");
    define_variable(global);
}

static void expression_statement(void) {
    expression();
    consume(T_SEMICOLON, "Expect ';' after expression.");
    emit(OP_POP);
}

static void if_statement(void) {
    consume(T_LPAREN, "Expect '(' after 'if'.");
    expression();
    consume(T_RPAREN, "Expect ')' after condition.");
    int then_jump = emit_jump(OP_JUMP_IF_FALSE);
    emit(OP_POP);
    statement();
    int else_jump = emit_jump(OP_JUMP);
    patch_jump(then_jump);
    emit(OP_POP);
    if (match(T_ELSE)) statement();
    patch_jump(else_jump);
}

static void begin_loop(Loop *l, int continue_target) {
    l->continue_target = continue_target;
    l->scope_depth = current->scope_depth;
    l->break_count = 0;
    l->enclosing = current->loop;
    current->loop = l;
}

static void end_loop(Loop *l) {
    for (int i = 0; i < l->break_count; i++) patch_jump(l->breaks[i]);
    current->loop = l->enclosing;
}

/* Emits pops for locals declared inside the loop without forgetting them
 * at compile time (the code after break/continue is still in scope). */
static void discard_loop_locals(Loop *l) {
    for (int i = current->local_count - 1; i >= 0 && current->locals[i].depth > l->scope_depth; i--)
        emit(current->locals[i].captured ? OP_CLOSE_UPVALUE : OP_POP);
}

static void while_statement(void) {
    int start = chunk()->count;
    Loop loop;
    begin_loop(&loop, start);
    consume(T_LPAREN, "Expect '(' after 'while'.");
    expression();
    consume(T_RPAREN, "Expect ')' after condition.");
    int exit_jump = emit_jump(OP_JUMP_IF_FALSE);
    emit(OP_POP);
    statement();
    emit_loop(start);
    patch_jump(exit_jump);
    emit(OP_POP);
    end_loop(&loop);
}

static void for_statement(void) {
    begin_scope();
    consume(T_LPAREN, "Expect '(' after 'for'.");
    if (match(T_SEMICOLON)) {
    } else if (match(T_LET)) {
        let_declaration();
    } else {
        expression_statement();
    }
    int loop_start = chunk()->count;
    int exit_jump = -1;
    if (!match(T_SEMICOLON)) {
        expression();
        consume(T_SEMICOLON, "Expect ';' after loop condition.");
        exit_jump = emit_jump(OP_JUMP_IF_FALSE);
        emit(OP_POP);
    }
    if (!match(T_RPAREN)) {
        int body_jump = emit_jump(OP_JUMP);
        int incr_start = chunk()->count;
        expression();
        emit(OP_POP);
        consume(T_RPAREN, "Expect ')' after for clauses.");
        emit_loop(loop_start);
        loop_start = incr_start;
        patch_jump(body_jump);
    }
    Loop loop;
    begin_loop(&loop, loop_start); /* continue → increment clause */
    statement();
    emit_loop(loop_start);
    if (exit_jump != -1) {
        patch_jump(exit_jump);
        emit(OP_POP);
    }
    end_loop(&loop);
    end_scope();
}

static void break_statement(void) {
    if (!current->loop) error("Can't use 'break' outside of a loop.");
    consume(T_SEMICOLON, "Expect ';' after 'break'.");
    if (!current->loop) return;
    discard_loop_locals(current->loop);
    if (current->loop->break_count == 64) {
        error("Too many breaks in one loop.");
        return;
    }
    current->loop->breaks[current->loop->break_count++] = emit_jump(OP_JUMP);
}

static void continue_statement(void) {
    if (!current->loop) error("Can't use 'continue' outside of a loop.");
    consume(T_SEMICOLON, "Expect ';' after 'continue'.");
    if (!current->loop) return;
    discard_loop_locals(current->loop);
    emit_loop(current->loop->continue_target);
}

static void return_statement(void) {
    if (current->kind == FN_SCRIPT) error("Can't return from top-level code.");
    if (match(T_SEMICOLON)) {
        emit2(OP_NIL, OP_RETURN);
    } else {
        expression();
        consume(T_SEMICOLON, "Expect ';' after return value.");
        emit(OP_RETURN);
    }
}

static void synchronize(void) {
    parser.panic = false;
    while (parser.current.type != T_EOF) {
        if (parser.previous.type == T_SEMICOLON) return;
        switch (parser.current.type) {
        case T_FN: case T_LET: case T_FOR: case T_IF: case T_WHILE: case T_RETURN: return;
        default: advance();
        }
    }
}

static void statement(void) {
    if (match(T_IF)) if_statement();
    else if (match(T_WHILE)) while_statement();
    else if (match(T_FOR)) for_statement();
    else if (match(T_RETURN)) return_statement();
    else if (match(T_BREAK)) break_statement();
    else if (match(T_CONTINUE)) continue_statement();
    else if (match(T_LBRACE)) {
        begin_scope();
        block();
        end_scope();
    } else expression_statement();
}

static void declaration(void) {
    if (match(T_LET)) let_declaration();
    else if (check(T_FN)) {
        /* `fn name(...)` declares; a bare `fn (...)` is an expression statement */
        advance();
        if (check(T_IDENTIFIER)) fn_declaration();
        else {
            function_body(FN_FUNCTION); /* anonymous fn used as expression statement */
            consume(T_SEMICOLON, "Expect ';' after expression.");
            emit(OP_POP);
        }
    } else statement();
    if (parser.panic) synchronize();
}

ObjFunction *compile(const char *source) {
    sc.start = sc.current = source;
    sc.line = 1;
    Compiler c;
    parser.had_error = parser.panic = false;
    init_compiler(&c, FN_SCRIPT);
    advance();
    while (!match(T_EOF)) declaration();
    ObjFunction *f = end_compiler();
    return parser.had_error ? NULL : f;
}

void compiler_mark_roots(void) {
    for (Compiler *c = current; c; c = c->enclosing) mark_object((Obj *)c->function);
}
