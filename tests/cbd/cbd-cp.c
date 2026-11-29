#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "csonpath_better_deal.h"

static int fallback_calls;
static int sets_applied;

static int fallback(struct cbd *nope, CSONPATH_JSON line, CSONPATH_JSON in,
		     CSONPATH_JSON out, CSONPATH_JSON extra_roots)
{
	(void)in;
	(void)extra_roots;
	(void)nope;

	CSONPATH_JSON cmd  = CSONPATH_AT(line, 0);
	CSONPATH_JSON path = CSONPATH_AT(line, 1);
	CSONPATH_JSON val  = CSONPATH_AT(line, 2);

	assert(CSONPATH_IS_STR(cmd));
	assert(CSONPATH_IS_STR(path));

	fallback_calls++;

	if (!strcmp(CSONPATH_GET_STR(cmd), "set")) {
		struct csonpath *p;

		assert(val);
		p = csonpath_new(CSONPATH_GET_STR(path));
		assert(p);
		assert(csonpath_update_or_create(p, out, val) == 1);
		csonpath_destroy(p);
		sets_applied++;
	}
	return 0;
}

static json_object *parse(const char *s)
{
	json_object *o = json_tokener_parse(s);
	assert(o);
	return o;
}

static json_object *field(json_object *o, const char *k)
{
	json_object *v = NULL;
	assert(json_object_object_get_ex(o, k, &v));
	return v;
}

static int has(json_object *o, const char *k)
{
	json_object *v = NULL;
	return json_object_object_get_ex(o, k, &v);
}

static void test_cp_only(void)
{
	struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cp\", \"$.a.b\",     \"$.copied\"],"
		" [\"cp\", \"$.list[0]\", \"$.first\"],"
		" [\"cp\", \"$.list[2]\", \"$.last\"]]");
	json_object *in = parse("{\"a\":{\"b\":42},\"list\":[7,8,9]}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run_(&cbd, in, NULL, NULL) == 0);

	assert(json_object_get_int(field(in, "copied")) == 42);
	assert(json_object_get_int(field(in, "first")) == 7);
	assert(json_object_get_int(field(in, "last")) == 9);

	assert(json_object_get_int(field(field(in, "a"), "b")) == 42);
	assert(json_object_array_length(field(in, "list")) == 3);

	cbd_destroy(&cbd);
	json_object_put(rules);
	json_object_put(in);
}

static void test_cp_and_fallback(void)
{
	struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cp\",  \"$.user.name\", \"$.name\"],"
		" [\"set\", \"$.greeting\",  \"hello\"],"
		" [\"cp\",  \"$.user.age\",  \"$.age\"],"
		" [\"set\", \"$.role\",      \"admin\"],"
		" [\"set\", \"$.count\",     3]]");
	json_object *in  = parse("{\"user\":{\"name\":\"alice\",\"age\":30}}");
	json_object *out = parse("{}");

	fallback_calls = 0;
	sets_applied = 0;

	assert(cbd_compile(&cbd, rules) == 0);

	/* cbd_compile() fait *cbd = {0}, donc le callback se pose après */
	cbd.unknow_callback = fallback;

	assert(cbd_run_(&cbd, in, out, NULL) == 0);

	assert(fallback_calls == 3);
	assert(sets_applied == 3);

	assert(!strcmp(json_object_get_string(field(out, "name")), "alice"));
	assert(json_object_get_int(field(out, "age")) == 30);
	assert(!strcmp(json_object_get_string(field(out, "greeting")), "hello"));
	assert(!strcmp(json_object_get_string(field(out, "role")), "admin"));
	assert(json_object_get_int(field(out, "count")) == 3);

	/* les cp lisent in, le fallback écrit out : in ne bouge pas */
	assert(has(in, "user"));
	assert(!has(in, "name"));
	assert(!has(in, "age"));
	assert(!has(in, "greeting"));
	assert(!has(in, "role"));
	assert(!has(in, "count"));

	cbd_destroy(&cbd);
	json_object_put(rules);
	json_object_put(in);
	json_object_put(out);
}

int main(void)
{
	test_cp_only();
	test_cp_and_fallback();
	return 0;
}
