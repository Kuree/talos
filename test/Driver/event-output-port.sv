// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Only an output port assigns the variable it connects to (IEEE 1800-2023 6.5,
// 23.3.3.2), so an output port of type event and its actual are one event: also
// through two ports, for an element of an array, and after the module assigns
// the port another event.
module source(output event e);
  initial begin #1 ->e; #1 ->e; end
endmodule

module mid(output event e);
  source s(e);
  always @(e) $display("mid %0t", $time);
endmodule

module merge(output event e, input event other);
  initial #3 e = other;
endmodule

module open(output event e);
  initial #1 ->e;
endmodule

module top;
  event e, array[2], merged, other;
  mid m(e);
  source s(array[1]);
  merge g(merged, other);
  open o(.e());
  always @(e) $display("top %0t", $time);
  always @(array[1]) $display("element %0t", $time);
  initial #4 @(merged) $display("merged %0t", $time);
  // CHECK-DAG: mid 1
  // CHECK-DAG: top 1
  // CHECK-DAG: element 1
  // CHECK-DAG: mid 2
  // CHECK-DAG: top 2
  // CHECK-DAG: element 2
  // CHECK: merged 5
  initial begin
    #5 ->other;
    #1 $finish(0);
  end
endmodule
