/* 极简 JSON 解析（对象 / 数组 / 字符串 / 数字 / 布尔 / null） */
#ifndef NR_JSON_H
#define NR_JSON_H

#include <stddef.h>

typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUM,
    JSON_STR,
    JSON_ARR,
    JSON_OBJ
} JsonType;

typedef struct JVal JVal;

typedef struct {
    char *key;
    JVal *val;
} JMember;

struct JVal {
    JsonType type;
    union {
        int boolean;
        struct {
            double d;
            long long i;
            int is_int;
        } num;
        struct {
            char *s;
            size_t len;
        } str;
        struct {
            JVal **items;
            size_t n;
        } arr;
        struct {
            JMember *members;
            size_t n;
        } obj;
    } u;
};

JVal *json_parse(const char *s, size_t len, char **err);
void json_free(JVal *v);

const JVal *json_obj_get(const JVal *o, const char *key);
const JVal *json_arr_get(const JVal *a, size_t i);
size_t json_len(const JVal *v);

const char *json_str(const JVal *o, const char *key);
long long json_int(const JVal *o, const char *key, long long def);
int json_bool(const JVal *o, const char *key, int def);

/* 数字或字符串统一取字符串（调用者 free）；取不到返回 NULL */
char *json_scalar_to_str(const JVal *o, const char *key);
int json_scalar_is(const JVal *o, const char *key, const char *text);

#endif
