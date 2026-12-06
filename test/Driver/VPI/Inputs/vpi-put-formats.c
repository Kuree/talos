#include "vpi_user.h"
#include <assert.h>

static void print_bits(const char *label, const char *name, vpiHandle object,
                       const char *status) {
  s_vpi_value result = {.format = vpiBinStrVal};
  vpi_get_value(object, &result);
  assert(!vpi_chk_error(0) && result.value.str);
  vpi_printf("%s %s: %s (%s)\n", label, name, result.value.str, status);
}

static const char *put_status(void) {
  s_vpi_error_info error;
  return vpi_chk_error(&error) ? error.message : "ok";
}

static void put_and_print(const char *label, const char *name,
                          s_vpi_value *value) {
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  assert(object);
  vpi_put_value(object, value, 0, vpiNoDelay);
  print_bits(label, name, object, put_status());
}

static void put_text(const char *label, PLI_INT32 format, const char *text) {
  s_vpi_value value = {.format = format, .value.str = (PLI_BYTE8 *)text};
  put_and_print(label, "top.four", &value);
  put_and_print(label, "top.two", &value);
}

static void put_real(const char *label, PLI_INT32 format, const char *text) {
  vpiHandle object = vpi_handle_by_name("top.number", 0);
  assert(object);
  s_vpi_value value = {.format = format, .value.str = (PLI_BYTE8 *)text};
  vpi_put_value(object, &value, 0, vpiNoDelay);
  const char *status = put_status();
  s_vpi_value result = {.format = vpiRealVal};
  vpi_get_value(object, &result);
  assert(!vpi_chk_error(0));
  vpi_printf("%s top.number: %g (%s)\n", label, result.value.real, status);
}

void exercise_formats(void) {
  put_text("octal", vpiOctStrVal, "X_z7");
  put_text("hex", vpiHexStrVal, "aF_zX");
  put_text("decimal", vpiDecStrVal, "8_193");
  put_text("short string", vpiStringVal, "A");
  put_text("long string", vpiStringVal, "x_B");
  s_vpi_time time = {.type = vpiSimTime, .high = 0x80000001, .low = 0xa57};
  s_vpi_value time_value = {.format = vpiTimeVal, .value.time = &time};
  put_and_print("time", "top.four", &time_value);
  put_and_print("time", "top.two", &time_value);
  put_and_print("time", "top.stamp", &time_value);
  put_and_print("wide time", "top.wide_four", &time_value);

  s_vpi_value octal = {.format = vpiOctStrVal,
                       .value.str = "7Z00000000000000000001x"};
  put_and_print("wide octal", "top.wide_four", &octal);
  put_and_print("wide octal", "top.wide_two", &octal);
  s_vpi_value decimal = {.format = vpiDecStrVal,
                         .value.str = "756316507022091616273"};
  put_and_print("wide decimal", "top.wide_four", &decimal);
  put_and_print("wide decimal", "top.wide_two", &decimal);
  octal.value.str = "800000"; // Invalid even when the digit would be discarded.
  put_and_print("invalid octal", "top.four", &octal);
  s_vpi_value hex = {.format = vpiHexStrVal, .value.str = "g12"};
  put_and_print("invalid hex", "top.four", &hex);
  decimal.value.str = "4x";
  put_and_print("invalid decimal", "top.four", &decimal);

  s_vpi_value string = {.format = vpiStringVal, .value.str = "packed text"};
  put_and_print("managed string", "top.message", &string);
  put_real("hex to real", vpiHexStrVal, "2A");
  put_real("string to real", vpiStringVal, "3");

  vpiHandle driven = vpi_handle_by_name("top.driven", 0);
  assert(driven);
  hex.value.str = "1xZ";
  vpi_put_value(driven, &hex, 0, vpiForceFlag);
  print_bits("force", "top.driven", driven, put_status());
  vpi_put_value(driven, &hex, 0, vpiReleaseFlag);
  const char *release_status = put_status();
  // The interface owns the returned string until the next get.
  vpi_printf("release as hex: %s\n", hex.value.str);
  print_bits("release", "top.driven", driven, release_status);

  vpiHandle four = vpi_handle_by_name("top.four", 0);
  char payload[] = "zx5";
  octal.value.str = payload;
  s_vpi_time delay = {.type = vpiSimTime, .low = 2};
  vpiHandle event =
      vpi_put_value(four, &octal, &delay, vpiTransportDelay | vpiReturnEvent);
  const char *schedule_status = put_status();
  payload[0] = '0';
  vpi_printf("delayed put pending: %d (%s)\n",
             event ? vpi_get(vpiScheduled, event) : 0, schedule_status);
  print_bits("before delay", "top.four", four, "ok");
}

void check_delayed_put(void) {
  vpiHandle four = vpi_handle_by_name("top.four", 0);
  print_bits("after delay", "top.four", four, "ok");
}
