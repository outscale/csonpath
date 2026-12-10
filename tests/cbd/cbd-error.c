#include <assert.h>
#include <string.h>

#include "csonpath_json-c.h"
#include "csonpath_better_deal.h"

static json_object *parse(const char *s)
{
	json_object *o = json_tokener_parse(s);
	assert(o);
	return o;
}

static int fail_callback(struct cbd *cbd, CSONPATH_JSON line,
			 CSONPATH_JSON in, CSONPATH_JSON out,
			 CSONPATH_JSON extra_roots)
{
	(void)cbd;
	(void)line;
	(void)in;
	(void)out;
	(void)extra_roots;
	return -1;
}

static void test_compile_bad_path(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", \"$.[\", \"$.b\"]]");

	assert(cbd_compile(&cbd, rules) < 0);
	assert(cbd.err == CBD_EPATH);
	assert(strstr(cbd_error(&cbd), "unclose union") != NULL);

	json_object_put(rules);
}

static void test_compile_rules_must_be_array(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("{\"not\": \"an array\"}");

	assert(cbd_compile(&cbd, rules) < 0);
	assert(cbd.err == CBD_ERULES);
	assert(strstr(cbd_error(&cbd), "rules must be an array") != NULL);

	json_object_put(rules);
}

static void test_compile_empty_cp_sources(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"cp\", [], \"$.b\"]]");

	assert(cbd_compile(&cbd, rules) < 0);
	assert(cbd.err == CBD_ERULES);
	assert(strstr(cbd_error(&cbd), "source list is empty") != NULL);

	json_object_put(rules);
}

static void test_compile_set_missing_value(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"set\", \"$.a\"]]");

	assert(cbd_compile(&cbd, rules) < 0);
	assert(cbd.err == CBD_ERULES);
	assert(strstr(cbd_error(&cbd), "set needs a value") != NULL);

	json_object_put(rules);
}

static void test_run_callback_failure(void)
{
	CBD_AUTO_DEINIT struct cbd cbd = {0};
	json_object *rules = parse("[[\"mark\", \"$.a\", 1]]");
	json_object *in = parse("{}");

	assert(cbd_compile(&cbd, rules) == 0);
	assert(cbd.err == CBD_EOK);
	assert(!strcmp(cbd_error(&cbd), ""));

	cbd.unknow_callback = fail_callback;
	assert(cbd_run(&cbd, in, NULL, NULL) < 0);
	assert(cbd.err == CBD_ECALLBACK);
	assert(!strcmp(cbd_error(&cbd), "callback failed"));

	json_object_put(rules);
	json_object_put(in);
}

int main(void)
{
	test_compile_bad_path();
	test_compile_rules_must_be_array();
	test_compile_empty_cp_sources();
	test_compile_set_missing_value();
	test_run_callback_failure();
	return 0;
}
