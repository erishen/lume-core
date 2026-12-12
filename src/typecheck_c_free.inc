/* Release the checker's own bookkeeping: the scope list with its symbol and
 * namespace chains, and the struct table. The Type* those point at is not
 * ours to free here — that is type_release_all()'s sweep. */
static void ck_free(Checker *c) {
    CScope *s = c->all_scopes;
    while (s) {
        CScope *sn = s->all_next;   /* read before s dies */
        CSym *it = s->syms;
        while (it) { CSym *nxt = it->next; free(it->name); free(it); it = nxt; }
        CNS *ns = s->nss;
        while (ns) { CNS *nxt = ns->next; free(ns->name); free(ns); ns = nxt; }
        free(s);
        s = sn;
    }
    StructDef *d = c->structs;
    while (d) {
        StructDef *dn = d->next;
        free(d->name);
        free(d);
        d = dn;
    }
    c->all_scopes = NULL;
    c->structs = NULL;
    EnumDef *e = c->enums;
    while (e) {
        EnumDef *en = e->next;
        for (int j = 0; j < e->vcount; j++) {
            free(e->vnames[j]);
            /* vfields[j]/vfield_types[j] shells: the field-name strings live
             * in the parse arena; the Type* payloads
             * belong to type_release_all(). Only the shells die here. */
            free(e->vfields[j]);
            free(e->vfield_types[j]);
        }
        free(e->vnames);
        free(e->vfields);
        free(e->vfield_types);
        free(e->vfield_counts);
        free(e->name);
        free(e);
        e = en;
    }
    c->enums = NULL;
}

