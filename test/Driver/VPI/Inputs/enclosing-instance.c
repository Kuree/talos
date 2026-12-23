#include "sv_vpi_user.h"
#include <stdio.h>

static void show(const char *name) {
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  if (!object) {
    printf("%s: not found\n", name);
    return;
  }
  vpiHandle module = vpi_handle(vpiModule, object);
  printf("%s: %s", name, module ? vpi_get_str(vpiFullName, module) : "none");
  vpiHandle instance = vpi_handle(vpiInstance, object);
  printf(" %s\n", instance ? vpi_get_str(vpiFullName, instance) : "none");
}

void walk(void) {
  static const char *const names[] = {"top.c.b.number",
                                      "top.c.b.vector",
                                      "top.c.b.vector[1]",
                                      "top.c.b.elements",
                                      "top.c.b.elements[1]",
                                      "top.c.b.record.field",
                                      "top.c.b.happened",
                                      "top.c.b.inner",
                                      "top.c.b.inner.deep",
                                      "top.c.b.gen",
                                      "top.c.b.gen.generated",
                                      "top.c.b.work.amount",
                                      "top.c.b.work.local_count",
                                      "top.c.b.count.from",
                                      "top.c.b.count.calls",
                                      "top.c.b.block",
                                      "top.c.b.block.kept",
                                      "top.c.work.amount",
                                      "top.c.block",
                                      "top.c.block.kept",
                                      "top.p",
                                      "top.p.tested",
                                      "pack::shared"};
  for (unsigned index = 0; index < sizeof names / sizeof *names; ++index)
    show(names[index]);
  fflush(stdout);
}
