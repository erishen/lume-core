#ifndef LUME_TYPECHECK_INTERNAL_H
#define LUME_TYPECHECK_INTERNAL_H

#include "lume.h"

/* 类型检查器内部结构与跨文件共享声明(typecheck.c / typecheck_expr.c /
 * typecheck_stmt.c)。Checker 在 type_check_module 中一次性构造,
 * 表达式与语句检查共享同一 scope / struct 表 / 错误状态。 */

/* ===================== checker state ===================== */

typedef struct CSym {
    char *name;
    Type *type;          /* can be NULL while a struct def is being filled */
    /* `let a = [];` with no annotation: the binding never states its element
     * type, and the emitters refuse handing it to a parameter already
     * resolved to, say, float[]. Recorded on the symbol because the type
     * alone cannot carry it -- `?[]` and "a list whose elements failed to
     * resolve" are both TY_LIST(any), and only the shape of the initializer
     * tells the two apart. Cleared on the first assignment that is not
     * another empty literal. */
    unsigned char empty_list_init;
    struct CSym *next;
} CSym;

/* A module namespace: `import "x.lume" as ns` registers ns here; member
 * lookups resolve through the module's export signatures. */
typedef struct CNS {
    char *name;
    struct Module *mod;
    struct CNS *next;
} CNS;

typedef struct CScope {
    struct CScope *parent;
    CSym *syms;
    CNS *nss;
    struct CScope *all_next; /* Checker->all_scopes chain, for ck_free();
                              * parent only points the other way */
    int fn_root;             /* set on the function-body scope: the boundary
                              * beyond which names are module globals/builtins
                              * (shadowing those via a local is safe — locals
                              * resolve before globals in every backend) */
} CScope;

typedef struct StructDef {
    char *name;
    Type *type;
    struct StructDef *next;
} StructDef;

/* A declared `enum X { ... }`. The def Type is TY_ENUM named X; the variant
 * payload types are the *resolved* ones (scalars only — see pass B). */
typedef struct EnumDef {
    char *name;
    Type *type;
    char **vnames;
    char ***vfields;
    Type ***vfield_types;
    int *vfield_counts;
    int vcount;
    struct EnumDef *next;
} EnumDef;

typedef struct {
    CScope *scope;
    CScope *all_scopes;      /* every scope created during this check */
    StructDef *structs;
    EnumDef *enums;
    Type *cur_ret;       /* enclosing function return type; NULL outside func */
    bool in_func;        /* inside a function body */
    int loop_depth;      /* nested for/while depth (for break/continue) */
    Type *param_hint;    /* one-shot: force a literal's first unannotated param */
    char *errbuf;
    size_t errbuf_size;
    bool failed;
    /* Pass D runs twice: the first walk only records Result payloads (so a `?`
     * on a function defined later in the file can be typed) and must not stop
     * at the first diagnostic, since the body it is walking may be exactly
     * where the real error is. `failed` is held while that walk is in
     * progress and replayed if it ends up set -- see ck_collect_note(). */
    bool collecting;
    bool collect_failed;
    /* First diagnostic noted during the collecting walk (see ck_fail). */
    char collect_err[256];
    /* module context (NULL for single-file / REPL checks): the module being
     * checked and the loader registry used to resolve `import "x" as ns`. */
    struct Module *self;
    struct Module **mods;
    int mod_count;
} Checker;

/* ---- 基础(typecheck.c) ---- */
Type *any_type(void);
const char *ty_str(Type *t);
void ck_fail(Checker *c, size_t line, const char *fmt, ...);
void export_add(Checker *c, const char *name, Type *t);
CScope *scope_new(CScope *parent);
void scope_put(CScope *s, const char *name, Type *t);
void scope_decl(Checker *c, CScope *s, const char *name, Type *t,
                size_t line); /* 同层重名编译错(用户声明之间, 内置名可遮蔽) */
bool is_builtin_name(const char *name);
Type *scope_get(CScope *s, const char *name);
/* The symbol itself, not just its type: `empty_list_init` lives there. */
CSym *scope_sym(CScope *s, const char *name);
/* Mark (or clear) "bound by a bare [] literal and never given a type". */
void scope_mark_empty_list(CScope *s, const char *name, int on);
void scope_put_ns(CScope *s, const char *name, Module *m);
Module *scope_get_ns(CScope *s, const char *name);
StructDef *find_struct(Checker *c, const char *name);
void add_struct(Checker *c, const char *name, Type *t);
EnumDef *find_enum(Checker *c, const char *name);
void add_enum(Checker *c, EnumDef *d);

/* Pattern-list validation shared by match arms and if-let (typecheck.c). */
int  ck_pat_list(Checker *c, MatchPat *pats, int patc, EnumDef *ed,
                 size_t line);
void ck_put_pat_binds(Checker *c, MatchPat *pats, int bindc, size_t line);
/* Resolve a constructor name to its enum def + variant index. */
EnumDef *find_ctor(Checker *c, const char *name, int *vidx);
/* Reject a let/param/func whose name would shadow a constructor. */
void ck_ctor_shadow(Checker *c, const char *name, size_t line);
Type *resolve(Checker *c, Type *t, size_t line);
void record_ok_payload(Checker *c, Type *lit_result, Type *payload, size_t line);
bool type_compat(Checker *c, Type *src, Type *dst, size_t line);
bool is_bool_ok(Checker *c, Type *t, size_t line);
void expect_compat(Checker *c, Type *actual, Type *expected,
                   size_t line, const char *what);
Type *arith_result(Type *a, Type *b);

/* ---- 表达式 / 语句检查(typecheck_expr.c / typecheck_stmt.c) ---- */
Type *ck_expr(Checker *c, Node *n, Type *expected);
void ck_stmt(Checker *c, Node *n);
void ck_stmt_mode(Checker *c, Node *n, bool collect);
void ck_blk(Checker *c, Node *n);
void ck_fn(Checker *c, char **names, Type *ft, Node *body, Node **defaults);

#endif /* LUME_TYPECHECK_INTERNAL_H */
