/* ============================================================================
 * interp_a_vm.inc — VM plumbing and string literal unescaping
 *
 * A fragment of interp.c, not a translation unit: it is #included by
 * interp.c in section order, so editing here is editing interp.c. Anything
 * that rebuilds build/interp.o must therefore depend on these fragments --
 * see INTERP_INCS in the Makefile.
 * ========================================================================== */

/* ---------- VM plumbing ---------- */

void vm_set_error(VM *vm, const char *fmt, ...) {
    if (vm->error) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(vm->error_msg, sizeof(vm->error_msg), fmt, ap);
    va_end(ap);
    vm->error = true;
}

/* OOM is fatal by policy: there is no meaningful recovery once the allocator
 * says no (the process cannot even build an error value), and every value
 * constructor promises a non-null result on pain of a 86-call-site audit.
 * Kept separate from vm_set_error so try() cannot swallow an allocation
 * failure — a half-initialised VM is worse than a clean exit. */
void vm_oom(const char *where) {
    fprintf(stderr, "lume: out of memory (%s)\n", where ? where : "allocation");
    exit(1);
}

void vm_push(VM *vm, Value v) {
    if (vm->stack_count >= AL_STACK_MAX) {
        vm_set_error(vm, "value stack overflow (max %d)", AL_STACK_MAX);
        return;
    }
    vm->stack[vm->stack_count++] = v;
}

Value vm_pop(VM *vm) {
    if (vm->stack_count <= 0) return val_null(); /* defensive underflow */
    return vm->stack[--vm->stack_count];
}

Value vm_peek(VM *vm, int depth) {
    if (vm->stack_count - 1 - depth < 0) return val_null();
    return vm->stack[vm->stack_count - 1 - depth];
}

/* ---------- string literal unescaping ---------- */

/* Thin wrapper over the shared table (value.c): s spans the raw lexeme
 * INCLUDING the surrounding quotes, so the body is s[1..n-1). Kept as a
 * function because every call site reads the quote-inclusive span straight off
 * the token. */
static char *unescape_literal(const char *s, int n, int *out_len) {
    size_t w = 0;
    char *buf = lume_unescape(s + 1, (size_t)(n - 2), &w);
    *out_len = (int)w;
    return buf;
}

#include "builtins.h"
