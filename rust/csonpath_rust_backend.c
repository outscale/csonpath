#define CSONPATH_STATINLINE
#include "csonpath_rust_backend.h"
#include "better_bee.h"

/*
 * BetterBee C ABI for the Rust frontend, mirroring csonpath_python.c:
 * BetterBee is compiled in the same translation unit as the backend.
 */
struct bb_rs {
	struct better_bee bb;
	int (*cb)(void *udata, void *line, void *in, void *out, void *extra_roots);
	void *udata;
};

static int bb_rs_trampoline(struct better_bee *bb, void *line, void *in,
			    void *out, void *extra_roots)
{
	struct bb_rs *h = bb->udata;

	return h->cb(h->udata, line, in, out, extra_roots);
}

void *bb_rs_new(void *rules)
{
	struct bb_rs *h = calloc(1, sizeof *h);

	if (!h)
		return NULL;
	bb_compile(&h->bb, rules);
	return h;
}

int bb_rs_errno(void *handle)
{
	struct bb_rs *h = handle;

	return h ? (int)h->bb.err : BB_ENOMEM;
}

const char *bb_rs_error(void *handle)
{
	struct bb_rs *h = handle;

	return h ? bb_error(&h->bb) : "";
}

int bb_rs_run(void *handle, void *in, void *out, void *extra_roots)
{
	struct bb_rs *h = handle;

	return h ? bb_run(&h->bb, in, out, extra_roots) : -1;
}

void bb_rs_set_callback(void *handle, int (*cb)(void *, void *, void *,
					       void *, void *), void *udata)
{
	struct bb_rs *h = handle;

	if (!h)
		return;
	h->cb = cb;
	h->udata = udata;
	if (cb) {
		h->bb.udata = h;
		h->bb.unknow_callback = bb_rs_trampoline;
	} else {
		h->bb.udata = NULL;
		h->bb.unknow_callback = NULL;
	}
}

void bb_rs_destroy(void *handle)
{
	struct bb_rs *h = handle;

	if (!h)
		return;
	bb_destroy(&h->bb);
	free(h);
}
