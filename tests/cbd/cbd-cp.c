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

	if (!strcmp(CSONPATH_GET_STR(cmd), "custom")) {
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
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cp\", \"$.a.b\",     \"$.copied\"],"
		" [\"cp\", \"$.list[0]\", \"$.first\"],"
		" [\"cp\", \"$.list[2]\", \"$.last\"]]");
	json_object *in = parse("{\"a\":{\"b\":42},\"list\":[7,8,9]}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	assert(json_object_get_int(field(in, "copied")) == 42);
	assert(json_object_get_int(field(in, "first")) == 7);
	assert(json_object_get_int(field(in, "last")) == 9);

	assert(json_object_get_int(field(field(in, "a"), "b")) == 42);
	assert(json_object_array_length(field(in, "list")) == 3);

	json_object_put(rules);
	json_object_put(in);
}

static void test_mk_array_and_object(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"mk-array\",  \"$.a\"],"
		" [\"mk-object\", \"$.b\"],"
		" [\"mk-object\", \"$.nested.deep\"]]");
	/* existing values must be overwritten, like the Python implementation */
	json_object *in = parse("{\"a\":1,\"b\":[2]}");

	fallback_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	cbd.unknow_callback = fallback;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	/* native rules must not go through the unknown-rule callback */
	assert(fallback_calls == 0);
	assert(json_object_get_type(field(in, "a")) == json_type_array);
	assert(json_object_array_length(field(in, "a")) == 0);
	assert(json_object_get_type(field(in, "b")) == json_type_object);
	assert(json_object_get_type(field(field(in, "nested"), "deep")) ==
	       json_type_object);

	json_object_put(rules);
	json_object_put(in);
}

static void test_set_values(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"set\", \"$.s\", \"hi\"],"
		" [\"set\", \"$.n\", 3],"
		" [\"set\", \"$.b\", true],"
		" [\"set\", \"$.o\", {\"a\":1}],"
		" [\"set\", \"$.a\", [1,2]],"
		" [\"change-val\", \"$.alias\", \"x\"]]");
	json_object *in = parse("{}");

	fallback_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	cbd.unknow_callback = fallback;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	assert(fallback_calls == 0);
	assert(!strcmp(json_object_get_string(field(in, "s")), "hi"));
	assert(json_object_get_int(field(in, "n")) == 3);
	assert(json_object_get_boolean(field(in, "b")) == 1);
	assert(json_object_get_int(field(field(in, "o"), "a")) == 1);
	assert(json_object_array_length(field(in, "a")) == 2);
	assert(!strcmp(json_object_get_string(field(in, "alias")), "x"));

	json_object_put(rules);
	json_object_put(in);
}

static void test_cp_and_fallback(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"cp\",  \"$.user.name\", \"$.name\"],"
		" [\"set\", \"$.greeting\",  \"hello\"],"
		" [\"cp\",  \"$.user.age\",  \"$.age\"],"
		" [\"custom\", \"$.role\",   \"admin\"],"
		" [\"set\", \"$.count\",     3]]");
	json_object *in  = parse("{\"user\":{\"name\":\"alice\",\"age\":30}}");
	json_object *out = parse("{}");

	fallback_calls = 0;
	sets_applied = 0;

	assert(cbd_compile(&cbd, rules) == 0);

	/* the callback is set on the already-compiled program */
	cbd.unknow_callback = fallback;

	assert(cbd_run(&cbd, in, out, NULL) == 0);

	assert(fallback_calls == 1);
	assert(sets_applied == 1);

	assert(!strcmp(json_object_get_string(field(out, "name")), "alice"));
	assert(json_object_get_int(field(out, "age")) == 30);
	assert(!strcmp(json_object_get_string(field(out, "greeting")), "hello"));
	assert(!strcmp(json_object_get_string(field(out, "role")), "admin"));
	assert(json_object_get_int(field(out, "count")) == 3);

	/* native cp/set and the fallback write out: in is untouched */
	assert(has(in, "user"));
	assert(!has(in, "name"));
	assert(!has(in, "age"));
	assert(!has(in, "greeting"));
	assert(!has(in, "role"));
	assert(!has(in, "count"));

	json_object_put(rules);
	json_object_put(in);
	json_object_put(out);
}

static void test_foreach_ref(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"foreach-ref\", \"$.items[*]\","
		"   [[\"cp\", \"$2.name\", \"$.out[$1].name\"]]],"
		" [\"cp\", \"$.items[0].city\", \"$.first_city\"]]");
	json_object *in = parse(
		"{\"items\":[{\"name\":\"Alice\",\"city\":\"Wonderland\"},"
		"           {\"name\":\"Bob\",\"city\":\"Builderland\"}],"
		" \"out\":[]}");
	json_object *out;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	out = field(in, "out");
	assert(json_object_array_length(out) == 2);
	assert(!strcmp(json_object_get_string(
		field(json_object_array_get_idx(out, 0), "name")), "Alice"));
	assert(!strcmp(json_object_get_string(
		field(json_object_array_get_idx(out, 1), "name")), "Bob"));

	/* the cp after the foreach must run once: this tests the skip */
	assert(!strcmp(json_object_get_string(field(in, "first_city")), "Wonderland"));

	json_object_put(rules);
	json_object_put(in);
}

static void test_foreach_ref_aliases(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"foreach-ref\", \"$.items[*]\","
		"   [[\"cp\", \"$item.name\", \"$.out[$index].name\"]]]]");
	json_object *in = parse(
		"{\"items\":[{\"name\":\"Alice\"},{\"name\":\"Bob\"}],"
		" \"out\":[]}");
	json_object *out;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	out = field(in, "out");
	assert(json_object_array_length(out) == 2);
	assert(!strcmp(json_object_get_string(
		field(json_object_array_get_idx(out, 0), "name")), "Alice"));
	assert(!strcmp(json_object_get_string(
		field(json_object_array_get_idx(out, 1), "name")), "Bob"));

	json_object_put(rules);
	json_object_put(in);
}

static void test_foreach_ref_nested(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"foreach-ref\", \"$.groups[*]\","
		"   [[\"foreach-ref\", \"$2.items[*]\","
		"      [[\"cp\", \"$2\", \"$.flat[$1]\"]]]]]]");
	json_object *in = parse(
		"{\"groups\":[{\"items\":[10,20]},{\"items\":[30]}],\"flat\":[]}");
	json_object *flat;

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	flat = field(in, "flat");
	assert(json_object_array_length(flat) == 2);
	assert(json_object_get_int(json_object_array_get_idx(flat, 0)) == 30);
	assert(json_object_get_int(json_object_array_get_idx(flat, 1)) == 20);

	json_object_put(rules);
	json_object_put(in);
}

static void test_extra_roots_cleared(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"foreach-ref\", \"$.nodes[*]\","
		"   [[\"cp\", \"$2.labels\", \"$.rels[$1].labels\"]], \"$.rels\"]]");
	json_object *in = parse(
		"{\"nodes\":[{\"labels\":{\"name\":\"a\"}}]}");
	json_object *in2 = parse(
		"{\"nodes\":[{\"labels\":{\"name\":\"b\"}}]}");
	json_object *rels;

	assert(cbd_compile(&cbd, rules) == 0);
	/* the handler table is bound by cbd_compile, before any run */
	assert(cbd.relocated == 1);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_FOREACH_REF]);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	/* compiled paths do not keep the run's $1/$2 */
	assert(cbd.ilst[0].t == CBD_FOREACH_REF);
	assert(cbd.ilst[0].foreach.src->extra_roots == CSONPATH_NULL);
	assert(cbd.ilst[0].foreach.path_to_count->extra_roots == CSONPATH_NULL);

	/* a run must not touch the binding made at compile time */
	assert(cbd.ilst[0].tp == cbd.labels[CBD_FOREACH_REF]);

	/* a second run on fresh input starts from scratch */
	assert(cbd_run(&cbd, in2, NULL, NULL) == 0);
	rels = field(in2, "rels");
	assert(json_object_array_length(rels) == 1);
	assert(!strcmp(json_object_get_string(
		field(field(json_object_array_get_idx(rels, 0), "labels"),
		      "name")), "b"));

	json_object_put(rules);
	json_object_put(in);
	json_object_put(in2);
}

static void test_non_string_path(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", 42]]");

	/* json-c would stringify 42 to "42" without CBD_GET_STR_STRICT */
	assert(cbd_compile(&cbd, rules) == -1);
	assert(cbd.err == CBD_ERULES);
	assert(cbd.errmsg);
	assert(strstr(cbd.errmsg, "path must be a string"));

	json_object_put(rules);
}

static void test_force_cp(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse(
		"[[\"force-cp\", \"$.present\", \"$.out.present\"],"
		" [\"force-cp\", \"$.null\",    \"$.out.null\", \"fb\"],"
		" [\"force-cp\", \"$.missing\", \"$.out.missing\"],"
		" [\"force-cp\", [\"$.p1\", \"$.p2\"], \"$.out.multi\"],"
		" [\"force-cp\", [\"$.m1\", \"$.m2\"], \"$.out.none\", 7]]");
	json_object *in = parse(
		"{\"present\":42,\"null\":null,\"p1\":null,\"p2\":5}");

	fallback_calls = 0;
	assert(cbd_compile(&cbd, rules) == 0);
	cbd.unknow_callback = fallback;
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);

	/* native: the unknown-rule callback must not be involved */
	assert(fallback_calls == 0);

	assert(json_object_get_int(field(field(in, "out"), "present")) == 42);
	assert(!strcmp(json_object_get_string(field(field(in, "out"), "null")),
		       "fb"));
	/* the default fallback is an explicit JSON null, not a missing key */
	assert(has(field(in, "out"), "missing"));
	assert(field(field(in, "out"), "missing") == NULL);
	/* first non-null source wins; all-missing uses the literal fallback */
	assert(json_object_get_int(field(field(in, "out"), "multi")) == 5);
	assert(json_object_get_int(field(field(in, "out"), "none")) == 7);

	json_object_put(rules);
	json_object_put(in);
}

static void test_compile_twice_rebinds(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.a\", \"$.b\"]]");
	json_object *rules2 = parse("[[\"set\", \"$.c\", 3]]");
	json_object *in = parse("{\"a\":1}");
	json_object *in2 = parse("{}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd_run(&cbd, in, NULL, NULL) == 0);
	assert(json_object_get_int(field(in, "b")) == 1);
	assert(cbd.ilst[0].t == CBD_CP);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_CP]);

	/* cbd_compile starts with cbd_destroy: no label or instruction from
	 * the previous program may survive into the new one */
	assert(cbd_compile(&cbd, rules2) == 0);
	assert(cbd.relocated == 1);
	assert(cbd.ilst[0].t == CBD_SET);
	assert(cbd.ilst[0].tp == cbd.labels[CBD_SET]);
	assert(cbd_run(&cbd, in2, NULL, NULL) == 0);
	assert(json_object_get_int(field(in2, "c")) == 3);

	json_object_put(rules);
	json_object_put(rules2);
	json_object_put(in);
	json_object_put(in2);
}

int main(void)
{
	test_cp_only();
	test_mk_array_and_object();
	test_set_values();
	test_cp_and_fallback();
	test_force_cp();
	test_compile_twice_rebinds();
	test_foreach_ref();
	test_foreach_ref_aliases();
	test_foreach_ref_nested();
	test_extra_roots_cleared();
	test_non_string_path();
	return 0;
}
