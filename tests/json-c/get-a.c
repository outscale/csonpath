#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "csonpath_json-c.h"

const char *json_str = "{"
  "\"0\": \"this is ZERO\","
  " \"a\": \"la y'a l'A\","
  " \"b\": { \"B\": \"la y'a l'B\"},"
  " \"array\": [0, \"ah\", \"oh\"]"
  "}";

#define TRY(a) assert((a));

int main(void)
{
  struct csonpath *p;
  struct json_object *jobj = json_tokener_parse(json_str);
  struct json_object *ret;

  TRY(p = csonpath_new("$.a"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'A"));

  csonpath_destroy(p);
  TRY(p = csonpath_new_ex(".a", CSONPATH_AUTO_ROOT, CSONPATH_NULL));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'A"));

  TRY(p = csonpath_set_path(p, "$['0']"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "this is ZERO"));

  TRY(p = csonpath_set_path(p, "$['b'].B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$['b'].B  "));
  ret = csonpath_find_first(p, jobj);
  assert(ret);

  TRY(p = csonpath_set_path(p, "$['b'].[\"B\"]  "));
  ret = csonpath_find_first(p, jobj);
  assert(ret);


  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$.b.B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$.z|$.b.B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$.z.a|$.b.B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$[0]|$.b.B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$.b.B|$.z"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$..B"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$..['B']"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  ret = csonpath_find_all(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 0)),
		 "la y'a l'B"));
  json_object_put(ret);

  TRY(p = csonpath_set_path(p, "$.b[\"B\"]"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

  TRY(p = csonpath_set_path(p, "$.c.B"));
  ret = csonpath_find_first(p, jobj);
  assert(!ret);

  TRY(p = csonpath_set_path(p, "$.array[1]"));
  ret = csonpath_find_first(p, jobj);
  assert(ret);
  assert(!strcmp(json_object_get_string(ret), "ah"));

  TRY(p = csonpath_set_path(p, "$.array[1]"));
  ret = csonpath_find_all(p, jobj);
  assert(ret);
  assert(json_object_array_get_idx(ret, 0));
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 0)), "ah"));
  json_object_put(ret);

  TRY(p = csonpath_set_path(p, "$.array[*]"));
  ret = csonpath_find_all(p, jobj);
  assert(ret);

  assert(!json_object_get_int(json_object_array_get_idx(ret, 0)));
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 1)), "ah"));
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 2)), "oh"));

  json_object_put(ret);

  /* redo all to check lib doesn't mess jobj */
  ret = csonpath_find_all(p, jobj);
  assert(ret);

  assert(!json_object_get_int(json_object_array_get_idx(ret, 0)));
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 1)), "ah"));
  assert(!strcmp(json_object_get_string(json_object_array_get_idx(ret, 2)), "oh"));
  json_object_put(ret);

  int iret = csonpath_remove(p, jobj);
  assert(iret == 3);
  struct json_object *array = json_object_object_get(jobj, "array");
  assert(array);
  assert(json_object_is_type(json_object_array_get_idx(array, 1), json_type_null));

  TRY(p = csonpath_set_path(p, "$.array"));
  iret = csonpath_remove(p, jobj);
  assert(iret == 1);
  assert(!json_object_object_get(jobj, "array"));

  /* Test with a large key (>255 chars) to overflow a char length storage */
  {
    const int key_len = 300;
    char *big_key = malloc(key_len + 1);
    memset(big_key, 'k', key_len);
    big_key[key_len] = '\0';

    struct json_object *big_obj = json_object_new_object();
    json_object_object_add(big_obj, big_key, json_object_new_string("big_value"));

    char *path = malloc(key_len + 10);
    sprintf(path, "$['%s']", big_key);
    TRY(p = csonpath_set_path(p, path));
    ret = csonpath_find_first(p, big_obj);
    assert(ret);
    assert(!strcmp(json_object_get_string(ret), "big_value"));

    free(path);
    json_object_put(big_obj);
    free(big_key);
  }

  /* extra roots: $1 refers to the first object in extra_roots */
  {
    struct json_object *extra = json_tokener_parse("{\"x\": \"B\"}");
    struct json_object *extra_roots = json_object_new_array();
    json_object_array_add(extra_roots, extra);

    TRY(p = csonpath_set_path(p, "$.b[$1.x]"));
    p->extra_roots = extra_roots;
    ret = csonpath_find_first(p, jobj);
    assert(ret);
    assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));

    p->extra_roots = NULL;
    json_object_put(extra_roots);
  }

  /* extra root aliases: [[name, idx]], idx is the N of $N */
  {
    struct json_object *extra = json_tokener_parse("{\"x\": \"B\"}");
    csonpath_destroy(p);
    struct json_object *extra2 = json_tokener_parse("{\"x\": \"B\"}");
    struct json_object *extra_roots = json_object_new_array();
    struct json_object *aliases = json_tokener_parse(
      "[[\"first\", 1], [\"second\", 2]]");
    json_object_array_add(extra_roots, extra);
    json_object_array_add(extra_roots, extra2);

    TRY(p = csonpath_new_ex("$.b[$first.x]", 0, aliases));
    p->extra_roots = extra_roots;
    ret = csonpath_find_first(p, jobj);
    assert(ret);
    assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));
    p->extra_roots = NULL;
    csonpath_destroy(p);

    TRY(p = csonpath_new_ex("$.b[$second.x]", 0, aliases));
    p->extra_roots = extra_roots;
    ret = csonpath_find_first(p, jobj);
    assert(ret);
    assert(!strcmp(json_object_get_string(ret), "la y'a l'B"));
    p->extra_roots = NULL;
    csonpath_destroy(p);

    TRY(p = csonpath_new_ex("$inconnu", CSONPATH_NO_DETROY, aliases));
    assert(p->compile_error);
    csonpath_destroy(p);

    json_object_put(aliases);
    json_object_put(extra_roots);
    TRY(p = csonpath_new("$.a"));
  }

  json_object_put(jobj);
  csonpath_destroy(p);
}
