/* `fn(<object>, <args...>)`: the object is always the opaque i8* the runtime
 * hands back, the remaining arguments are spelled by the caller so that a
 * map's key (i8*) and value (i64/double/i8*) can differ, and the result is
 * the helper's own return type. */
static Val rt_call(CG *g, Type *rty, const char *fn, int n,
                   LLVMTypeRef *ats, LLVMValueRef *vs)
{
    AT(g);
    LLVMTypeRef fty = LLVMFunctionType(ty_of(g, rty), ats, (unsigned)n, 0);
    LLVMValueRef r = LLVMBuildCall2(g->ab, fty,
                                    rt_decl(g, fn, ty_of(g, rty), ats, n),
                                    vs, (unsigned)n, "r");
    return r ? val_make(rty, r) : (Val){ NULL, NULL };
}

/* Declare a runtime helper (src/rt.c) once, then hand it back. */
static LLVMValueRef rt_decl(CG *g, const char *name, LLVMTypeRef ret,
                            LLVMTypeRef *params, int n)
{
    LLVMValueRef fn = LLVMGetNamedFunction(g->mod, name);
    if (fn) return fn;
    return LLVMAddFunction(g->mod, name, LLVMFunctionType(ret, params, (unsigned)n, 0));
}

