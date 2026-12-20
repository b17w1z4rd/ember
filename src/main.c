#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ember.h"

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "ember: cannot open \"%s\"\n", path);
        exit(74);
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    char *buf = malloc((size_t)size + 1);
    size_t n = fread(buf, 1, (size_t)size, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static void repl(void) {
    char line[4096];
    printf("ember 0.1  (Ctrl-D to exit)\n");
    for (;;) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) {
            putchar('\n');
            break;
        }
        interpret(line);
    }
}

int main(int argc, char **argv) {
    init_vm();
    int status = 0;
    if (argc == 1) {
        repl();
    } else if (argc == 2) {
        char *src = read_file(argv[1]);
        InterpretResult r = interpret(src);
        free(src);
        status = r == INTERPRET_COMPILE_ERROR ? 65 : r == INTERPRET_RUNTIME_ERROR ? 70 : 0;
    } else {
        fprintf(stderr, "usage: ember [script.em]\n");
        status = 64;
    }
    if (getenv("EMBER_GC_LOG")) fprintf(stderr, "[gc] %zu collections\n", vm.collections);
    free_vm();
    return status;
}
