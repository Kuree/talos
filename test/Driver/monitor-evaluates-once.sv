// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor displays the value that the end of the time
// step compared. What a function in its list does so happens once in a step.
// $monitoron displays at once and evaluates the list again.
module top;
  int a, b;
  function automatic int log_int(input int v);
    $display("I %0d", v);
    return v;
  endfunction
  function automatic string log_string(input int v);
    $display("S %0d", v);
    return $sformatf("<%0d>", v);
  endfunction
  initial begin
    $monitor("%0d: %0d %s %0d", $time, log_int(a), log_string(b), a + b);
    #1 a = 3;
    #1 b = 4;
    #1 $monitoroff;
    a = 6;
    #1 $monitoron;
    #1 $finish(0);
  end
endmodule

// CHECK: I 0
// CHECK-NEXT: S 0
// CHECK-NEXT: 0: 0 <0> 0
// CHECK-NEXT: I 3
// CHECK-NEXT: S 0
// CHECK-NEXT: 1: 3 <0> 3
// CHECK-NEXT: I 3
// CHECK-NEXT: S 4
// CHECK-NEXT: 2: 3 <4> 7
// CHECK-NEXT: I 6
// CHECK-NEXT: S 4
// CHECK-NEXT: 4: 6 <4> 10
// CHECK-NOT: {{^[IS] }}
