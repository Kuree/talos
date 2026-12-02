#include "svdpi.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
  int32_t id;
  const char *label;
} tagged_t;

extern void take_string(const char *value);
extern void take_inout_string(const char **value);

const char *null_result(void) { return NULL; }

void null_output(const char **value) { *value = NULL; }

void null_inout(const char **value) { *value = NULL; }

void null_member(tagged_t *value) {
  value->id = 5;
  value->label = NULL;
}

void export_null(void) {
  take_string(NULL);
  const char *value = NULL;
  take_inout_string(&value);
}
