// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.7: a function that a member of an event list calls
// may resume a process. The members before it, whose expressions have been
// evaluated by then, still occur: a clocking block event, and a property of an
// object, also of one that a condition selects.

class Box; bit value; endclass

module top;
  bit clk, high, choose;
  Box first = new, second = new;
  process other;
  clocking cb @(posedge clk); endclocking
  function automatic bit resumes();
    other.resume();
    return high;
  endfunction
  initial begin other = process::self(); #20; end
  initial #1 @(cb or posedge resumes()) $display("block %0t", $time);
  initial #1 @(posedge first.value or posedge resumes()) $display("property %0t", $time);
  initial #1 @(posedge (choose ? first.value : second.value) or posedge resumes())
    $display("choice %0t", $time);
  initial #1 @(posedge resumes() or posedge first.value) $display("last %0t", $time);
  initial begin
    #2 second.value = 1;
    #1 first.value = 1;
    #1 clk = 1;
    #1 high = 1;
    #1 $display("end");
  end
endmodule

// CHECK: choice 2
// CHECK-DAG: property 3
// CHECK-DAG: last 3
// CHECK: block 4
// CHECK-NEXT: end
