#ifndef JV_PRIVATE
#define JV_PRIVATE

int jvp_number_cmp(jv, jv);
int jvp_number_is_nan(jv);
int jvp_string_cmp(jv, jv);
int jvp_object_cmp(jv, jv, int);
int jvp_cmp(jv, jv, int);

#endif //JV_PRIVATE
