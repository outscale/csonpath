#define CSONPATH_STATINLINE
#include "csonpath_rust_backend.h"
#include "csonpath_better_deal.h"

/*
 * csonpathBetterDeal C ABI for the Rust frontend, mirroring csonpath_python.c:
 * csonpathBetterDeal is compiled in the same translation unit as the backend.
 */
struct cbd_rs {
	struct cbd cbd;
	int (*cb)(void *udata, void *line, void *in, void *out, void *extra_roots);
	void *udata;
};

static int cbd_rs_trampoline(struct cbd *cbd, void *line, void *in,
			    void *out, void *extra_roots)
{
	struct cbd_rs *h = cbd->udata;

	return h->cb(h->udata, line, in, out, extra_roots);
}

void *cbd_rs_new(void *rules)
{
	struct cbd_rs *h = calloc(1, sizeof *h);

	if (!h)
		return NULL;
	cbd_compile(&h->cbd, rules);
	return h;
}

int cbd_rs_errno(void *handle)
{
	struct cbd_rs *h = handle;

	return h ? (int)h->cbd.err : CBD_ENOMEM;
}

const char *cbd_rs_error(void *handle)
{
	struct cbd_rs *h = handle;

	return h ? cbd_error(&h->cbd) : "";
}

int cbd_rs_run(void *handle, void *in, void *out, void *extra_roots)
{
	struct cbd_rs *h = handle;

	return h ? cbd_run(&h->cbd, in, out, extra_roots) : -1;
}

void cbd_rs_set_callback(void *handle, int (*cb)(void *, void *, void *,
					       void *, void *), void *udata)
{
	struct cbd_rs *h = handle;

	if (!h)
		return;
	h->cb = cb;
	h->udata = udata;
	if (cb) {
		h->cbd.udata = h;
		h->cbd.unknow_callback = cbd_rs_trampoline;
	} else {
		h->cbd.udata = NULL;
		h->cbd.unknow_callback = NULL;
	}
}

void cbd_rs_destroy(void *handle)
{
	struct cbd_rs *h = handle;

	if (!h)
		return;
	cbd_destroy(&h->cbd);
	free(h);
}
