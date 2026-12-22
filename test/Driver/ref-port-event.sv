// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A ref port is the variable it connects to (IEEE 1800-2023 23.3.3.2), also a
// named event: a trigger on either side is seen on both, through any number of
// ports, for an element of an array of events, and after the module assigns
// the event (15.5.5.1).
module leaf(ref event e);
  initial #1 ->e;
  always @(e) $display("leaf %0t", $time);
endmodule

module mid(ref event e);
  leaf l(e);
endmodule

module merge(ref event e, input event other);
  initial #5 e = other;
endmodule

module reader(input event e);
  initial #6 @(e) $display("reader %0t", $time);
endmodule

module top;
  event e, array[2], merged, source;
  mid whole(e);
  mid element(array[1]);
  merge m(merged, source);
  reader r(merged);
  always @(e) $display("whole %0t", $time);
  always @(array[1]) $display("element %0t", $time);
  initial begin
    // CHECK-DAG: leaf 1
    // CHECK-DAG: leaf 1
    // CHECK-DAG: whole 1
    // CHECK-DAG: element 1
    // CHECK-DAG: leaf 2
    // CHECK-DAG: whole 2
    #2 ->e;
    // CHECK-DAG: leaf 3
    // CHECK-DAG: element 3
    #1 ->array[1];
    // CHECK: reader 8
    #5 ->source;
    // CHECK-NEXT: end
    #1 $display("end");
    $finish(0);
  end
endmodule
