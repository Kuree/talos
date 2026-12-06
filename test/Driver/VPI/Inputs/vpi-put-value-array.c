#include "sv_vpi_user.h"
#include <stddef.h>
#include <stdint.h>

static int put(char *name, s_vpi_arrayvalue value, PLI_INT32 *start,
               PLI_UINT32 count, PLI_INT32 expected) {
  vpiHandle array = vpi_handle_by_name(name, NULL);
  if (!array) {
    vpi_printf("missing array %s\n", name);
    return 0;
  }
  vpi_put_value_array(array, &value, start, count);
  s_vpi_error_info error = {0};
  PLI_INT32 level = vpi_chk_error(&error);
  if (level != expected)
    vpi_printf("%s: expected VPI level %d, got %d (%s)\n", name, expected,
               level, error.message ? error.message : "");
  vpi_release_handle(array);
  return level == expected;
}

static int matrix_value_at(PLI_INT32 *indices) {
  vpiHandle matrix = vpi_handle_by_name("top.matrix", NULL);
  if (!matrix)
    return 0;
  s_vpi_arrayvalue value = {.format = vpiIntVal};
  vpi_get_value_array(matrix, &value, indices, 1);
  int result = value.value.integers ? value.value.integers[0] : 0;
  vpi_release_handle(matrix);
  return result;
}

int put_array_formats(void) {
  PLI_INT32 zero[] = {0};
  PLI_INT32 start[] = {1, 4};
  PLI_INT32 integers[] = {10, 20, 30, 40, 50};
  PLI_INT16 shorts[] = {-42, 32767};
  PLI_INT64 longs[] = {-INT64_C(0x100000002), INT64_C(0x123456789abcdef)};
  double reals[] = {1.5, -0.25};
  float shortreals[] = {2.25f, -1.5f};
  s_vpi_time times[] = {{vpiSimTime, 0x12345678, 0x9abcdef0, 0},
                        {vpiSimTime, 1, 7, 0}};
  s_vpi_vecval vectors[] = {
      {0xdeadbeef, 0xf}, {3, 0}, {0xcafef000, 0xf}, {1, 0}};
  PLI_BYTE8 raw2[] = {(PLI_BYTE8)0xa5, 1, 0x5a, 0};
  PLI_BYTE8 raw4[] = {(PLI_BYTE8)0x81, 1, 3, 0, 0x55, 0, (PLI_BYTE8)0x80, 1};
  return put("top.matrix",
             (s_vpi_arrayvalue){.format = vpiIntVal,
                                .flags = vpiNoDelay,
                                .value.integers = integers},
             start, 5, 0) &&
         matrix_value_at(start) == integers[0] &&
         put("top.shorts",
             (s_vpi_arrayvalue){.format = vpiShortIntVal,
                                .value.shortints = shorts},
             zero, 2, 0) &&
         put("top.longs",
             (s_vpi_arrayvalue){.format = vpiLongIntVal,
                                .value.longints = longs},
             zero, 2, 0) &&
         put("top.numbers",
             (s_vpi_arrayvalue){.format = vpiRealVal, .value.reals = reals},
             zero, 2, 0) &&
         put("top.small_numbers",
             (s_vpi_arrayvalue){.format = vpiShortRealVal,
                                .value.shortreals = shortreals},
             zero, 2, 0) &&
         put("top.times",
             (s_vpi_arrayvalue){.format = vpiTimeVal, .value.times = times},
             zero, 2, 0) &&
         put("top.vectors",
             (s_vpi_arrayvalue){.format = vpiVectorVal,
                                .value.vectors = vectors},
             zero, 2, 0) &&
         put("top.raw2",
             (s_vpi_arrayvalue){.format = vpiRawTwoStateVal,
                                .value.rawvals = raw2},
             zero, 2, 0) &&
         put("top.raw4",
             (s_vpi_arrayvalue){.format = vpiRawFourStateVal,
                                .value.rawvals = raw4},
             zero, 2, 0) &&
         put("top.raw4_as_two",
             (s_vpi_arrayvalue){.format = vpiRawFourStateVal,
                                .value.rawvals = raw4},
             zero, 2, 0);
}

int put_array_errors(void) {
  PLI_INT32 zero[] = {0};
  PLI_INT32 last[] = {-1, 5};
  PLI_INT32 integers[] = {99, 98};
  s_vpi_arrayvalue value = {.format = vpiIntVal, .value.integers = integers};
  if (!put("top.matrix", value, last, 2, vpiError) ||
      !put("top.dynamic_values", value, zero, 1, vpiError))
    return 0;
  value.flags = vpiReturnEvent;
  if (!put("top.matrix", value, last, 1, vpiError))
    return 0;
  value.flags = 0;
  value.format = vpiBinStrVal;
  return put("top.matrix", value, last, 1, vpiError);
}

int put_array_nets(void) {
  PLI_INT32 zero[] = {0};
  s_vpi_vecval values[] = {{10, 0}, {11, 0}};
  return put(
      "top.driven",
      (s_vpi_arrayvalue){.format = vpiVectorVal, .value.vectors = values}, zero,
      2, 0);
}

int put_array_with_switch(void) {
  PLI_INT32 zero[] = {0};
  s_vpi_vecval values[] = {{10, 0}, {11, 0}};
  return put(
      "top.with_switch",
      (s_vpi_arrayvalue){.format = vpiVectorVal, .value.vectors = values}, zero,
      2, vpiNotice);
}

int put_array_quiet(int suppress, int fill) {
  PLI_INT32 zero[] = {0};
  PLI_INT32 value[] = {fill};
  s_vpi_arrayvalue array = {
      .format = vpiIntVal, .flags = vpiOneValue, .value.integers = value};
  if (suppress)
    array.flags |= vpiPropagateOff;
  return put("top.quiet", array, zero, 2, 0);
}

static int element_changes;

static PLI_INT32 count_element_change(p_cb_data callback) {
  (void)callback;
  ++element_changes;
  return 0;
}

int watch_array_element(void) {
  vpiHandle array = vpi_handle_by_name("top.quiet", NULL);
  if (!array)
    return 0;
  vpiHandle element = vpi_handle_by_index(array, 0);
  vpi_release_handle(array);
  if (!element)
    return 0;
  s_vpi_time time = {.type = vpiSuppressTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data callback = {.reason = cbValueChange,
                        .cb_rtn = count_element_change,
                        .obj = element,
                        .time = &time,
                        .value = &value};
  if (vpi_register_cb(&callback))
    return 1;
  s_vpi_error_info error = {0};
  if (vpi_chk_error(&error) && error.message)
    vpi_printf("watch array element: %s\n", error.message);
  return 0;
}

int array_element_changes(void) { return element_changes; }
