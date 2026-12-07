// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim && FileCheck %s < %t/first.evcd
// RUN: FileCheck %s --check-prefix=SECOND < %t/second.evcd
// RUN: cd %t && not --status=2 %t/sim +repeat_file 2>&1 \
// RUN:   | FileCheck %s --check-prefix=FILE
// RUN: cd %t && not --status=2 %t/sim +repeat_scope 2>&1 \
// RUN:   | FileCheck %s --check-prefix=SCOPE
// RUN: cd %t && not --status=2 %t/sim +late 2>&1 \
// RUN:   | FileCheck %s --check-prefix=LATE
// RUN: not talos -O1 -fno-lto --vpi=off -DSCOPE_TWICE -emit-sim %s \
// RUN:   -o /dev/null 2>&1 | FileCheck %s --check-prefix=CALL

// IEEE 1800-2023 21.7.3.1 (lrm-2023.txt:45765-45772): each scope in a
// scope_list shall be unique, also across calls; all $dumpports calls shall
// execute at the same simulation time; and specifying the same filename
// multiple times is not allowed. Talos reads each rule as an error. Calls
// naming different files and scopes at the same time each get their file.

module cellx(input logic a, output wire z);
  assign z = a;
endmodule

module top;
  logic a = 0;
  wire p, q;
  cellx first(a, p), second(a, q);
  initial begin
`ifdef SCOPE_TWICE
    $dumpports(first, second, first, "twice.evcd");
`endif
    $dumpports(first, "first.evcd");
    if ($test$plusargs("repeat_file"))
      $dumpports(second, "first.evcd");
    else if ($test$plusargs("repeat_scope"))
      $dumpports(first, "second.evcd");
    else if ($test$plusargs("late"))
      #1 $dumpports(second, "second.evcd");
    else
      $dumpports(second, "second.evcd");
    #1 a = 1;
    #1 $finish;
  end
endmodule

// CHECK: $scope module first $end
// CHECK-NOT: $scope
// CHECK: $enddefinitions $end

// SECOND: $scope module second $end
// SECOND-NOT: $scope
// SECOND: $enddefinitions $end

// FILE: error: $dumpports file name "first.evcd" was already specified; each file name shall be unique (status 2)
// SCOPE: error: $dumpports selects top.first more than once; the scopes of all calls shall be unique (status 2)
// LATE: error: $dumpports executes at a later simulation time than an earlier $dumpports call; all calls shall execute at the same time (status 2)
// CALL: error: $dumpports selects top.first more than once; each scope shall be unique
