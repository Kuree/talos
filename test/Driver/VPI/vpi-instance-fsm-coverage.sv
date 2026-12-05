// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -c -fPIC %t/query.c -I%resource_dir/include -o %t/query.o
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O0 --vpi=full --coverage=fsm %t/test.sv %t/query.o -o %t/sim
// RUN: %t/sim --no-coverage-dump | FileCheck %s

// CHECK: parent=0 first=2 second=1
// CHECK-NEXT: HDL first=2 second=1
// CHECK-NEXT: reset=1
// CHECK-NEXT: parent=0 first=0 second=1

//--- test.sv
module leaf;
  /* tool state_vector state enum STATES */
  logic [1:0] state = 0;
  parameter /* tool enum STATES */ S0 = 0, S1 = 1, S2 = 2;
endmodule

module top;
  leaf first(), second();
  import "DPI-C" context function void query();
  initial begin
    #1 first.state = first.S1;
    #1 query();
    $display("HDL first=%0d second=%0d",
             $coverage_get(`SV_COV_FSM_STATE, `SV_COV_MODULE, first),
             $coverage_get(`SV_COV_FSM_STATE, `SV_COV_MODULE, second));
    $display("reset=%0d",
             $coverage_control(`SV_COV_RESET, `SV_COV_FSM_STATE,
                               `SV_COV_MODULE, first));
    query();
    $finish;
  end
endmodule

//--- query.c
#include "sv_vpi_user.h"
#include <stdio.h>

static int fsm_coverage(char *path) {
  vpiHandle inst = vpi_handle_by_name(path, NULL);
  int covered = vpi_get(vpiFsmStateCoverage, inst);
  vpi_release_handle(inst);
  return covered;
}

void query(void) {
  printf("parent=%d first=%d second=%d\n", fsm_coverage("top"),
         fsm_coverage("top.first"), fsm_coverage("top.second"));
}
