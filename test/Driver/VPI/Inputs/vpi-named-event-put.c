#include "sv_vpi_user.h"
#include <stdio.h>

static void report(const char *what) {
  s_vpi_error_info info;
  printf("%s error=%s\n", what,
         vpi_chk_error(&info) && info.message ? info.message : "none");
}

// IEEE 1800-2023 38.34: a put to a named event toggles it, needs no value and
// accepts NULL; any supplied value is ignored.
void put_null(void) {
  vpi_put_value(vpi_handle_by_name("top.e", NULL), NULL, NULL, vpiNoDelay);
  report("null");
}

// vpiReturnEvent asks for the event a delayed put schedules; a put without
// delay returns NULL.
void put_int(void) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = 7;
  vpiHandle event = vpi_put_value(vpi_handle_by_name("top.e", NULL), &value,
                                  NULL, vpiNoDelay | vpiReturnEvent);
  report(event ? "int returned an event," : "int");
}

void put_element(void) {
  vpiHandle array = vpi_handle_by_name("top.ea", NULL);
  vpi_put_value(vpi_handle_by_index(array, 1), NULL, NULL, vpiNoDelay);
  report("element");
}

void put_delayed(void) {
  s_vpi_time delay = {vpiSimTime, 0, 1, 0.0};
  vpi_put_value(vpi_handle_by_name("top.e", NULL), NULL, &delay,
                vpiInertialDelay);
  report("delayed");
}

static vpiHandle toggle(vpiHandle object, PLI_UINT32 delay, PLI_INT32 flags) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0.0};
  return vpi_put_value(object, NULL, &time, flags);
}

// A delay mode schedules the toggle as an event: vpiReturnEvent returns it,
// vpiCancelEvent removes it, and a vpiInertialDelay put removes the events
// already scheduled on the same named event or event array element.
void put_scheduled(void) {
  vpiHandle e = vpi_handle_by_name("top.e", NULL);
  vpiHandle cancelled = toggle(e, 1, vpiPureTransportDelay | vpiReturnEvent);
  vpi_put_value(cancelled, NULL, NULL, vpiCancelEvent);
  report("cancel");
  toggle(e, 2, vpiInertialDelay);
  toggle(e, 3, vpiInertialDelay);
  report("inertial");
  vpiHandle element =
      vpi_handle_by_index(vpi_handle_by_name("top.ea", NULL), 1);
  vpiHandle removed = toggle(element, 1, vpiInertialDelay | vpiReturnEvent);
  vpiHandle kept = toggle(element, 2, vpiInertialDelay | vpiReturnEvent);
  printf("element scheduled=%d,%d\n", vpi_get(vpiScheduled, removed),
         vpi_get(vpiScheduled, kept));
}

// A class object's event field could be reclaimed before a delayed toggle.
void put_class_event(void) {
  vpiHandle object = vpi_handle(vpiClassObj, vpi_handle_by_name("top.c", NULL));
  vpiHandle events = vpi_iterate(vpiNamedEvent, object);
  toggle(vpi_scan(events), 1, vpiInertialDelay);
  report("class");
  vpi_release_handle(events);
}
