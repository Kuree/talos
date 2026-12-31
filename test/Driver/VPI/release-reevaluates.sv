// RUN: %target_clang %target_pic -c %S/Inputs/release-reevaluates.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.o3
// RUN: %t.o3 | FileCheck %s --implicit-check-not='$release_epoch'
// RUN: talos --vpi=full -O1 --native-scheduler=generic %s %t.o -o %t.generic
// RUN: %t.generic | FileCheck %s --implicit-check-not='$release_epoch'
// RUN: talos --vpi=full --execution-tier=bytecode %s %t.o -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s --implicit-check-not='$release_epoch'

// IEEE 1800-2023 10.6.2, 38.34: vpiReleaseFlag is a release statement, which
// evaluates again what drives the variable.
module leaf(input var int port);
endmodule

module top;
  import "DPI-C" context function void force_value(string name, int value);
  import "DPI-C" context function void release_value(string name);
  import "DPI-C" context function void list_variables(string scope);
  int data, late, assigned;
  logic [7:0] parts;
  // A name that the compiler also uses.
  int __talos_release_epoch = 3;
  int calls;
  function automatic int count(int value);
    calls++;
    return value;
  endfunction

  leaf u(data + $time);
  assign parts[3:0] = $time;
  assign parts[7:4] = 5;
  assign #2 late = $time;
  int changes;
  always @(parts) changes++;

  initial begin
    assign assigned = count(7);
    // CHECK: calls 1
    #1 $display("calls %0d", calls);
    force_value("top.u.port", 9);
    force_value("top.parts", 8'h55);
    force_value("top.late", 9);
    force_value("top.assigned", 9);
    #1 changes = 0;
    #3 release_value("top.u.port");
    release_value("top.parts");
    release_value("top.late");
    release_value("top.assigned");
    // CHECK-NEXT: at once 55 0
    $display("at once %h %0d", parts, late);
    #0 #0;
    // CHECK-NEXT: settled 5 55 7 2 0
    $display("settled %0d %h %0d %0d %0d", u.port, parts, assigned, calls,
             changes);
    // CHECK-NEXT: late 5
    #3 $display("late %0d", late);
    // CHECK-DAG: variable data
    // CHECK-DAG: variable late
    // CHECK-DAG: variable assigned
    // CHECK-DAG: variable parts
    // CHECK-DAG: variable __talos_release_epoch
    // CHECK-DAG: variable calls
    // CHECK-DAG: variable changes
    // CHECK: end 3
    list_variables("top");
    $display("end %0d", __talos_release_epoch);
  end
endmodule
