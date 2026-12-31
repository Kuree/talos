// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor compares its arguments at the end of a time
// step. A function with an effect runs for that comparison only if a variable
// that the list reads has another value then, so an input that changes and
// returns within the step runs nothing. A bit of `n` that the argument does not
// use counts as a change of `n`. The second monitor reads more than the end of a
// step compares word by word.
module top;
  bit x;
  bit [3:0] n;
  bit [8191:0] wide;
  function automatic int log(input bit v);
    $display("I %0d", v);
    return v;
  endfunction
  function automatic int log_wide(input bit v);
    $display("W %0d", v);
    return v;
  endfunction
  initial begin
    $monitor("%0d: %0d", $time, log(n[2] ^ x));
    $fmonitor(1, "%0d: wide %0d %0h", $time, log_wide(x), wide);
    #1 x = 1;
    #0 x = 0;
    #1 n[1] = 1;
    #1 n[2] = 1;
    #1 $display("END");
    $finish(0);
  end
endmodule

// CHECK: I 0
// CHECK: W 0
// CHECK-NEXT: 0: wide 0 0
// CHECK-NEXT: I 0
// CHECK-NEXT: I 1
// CHECK-NEXT: 3: 1
// CHECK-NEXT: END
// CHECK-NOT: {{^[IW] }}
