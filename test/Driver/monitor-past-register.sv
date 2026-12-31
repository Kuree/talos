// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A monitor that shares a history with an always block displays in the time step
// after a tick that changes the value which it reads, here the sample of three
// ticks ago, and in no other step, although each evaluation draws another
// number. That holds also for a tick in the time step of $monitoron, which
// displays at once (IEEE 1800-2023 16.9.3, 18.13.1, 21.2.3).
module top;
  bit clk;
  int v, sum;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    v <= v < 2 ? v + 1 : v;
    sum <= sum + $past(v, 1) + $past(v, 3);
  end
  function automatic int unsigned draw();
    return $urandom();
  endfunction
  initial $monitor("%0t v %0d %h", $time, $past(v, 3, , @(posedge clk)), draw());
  initial begin
    #42 $monitoroff;
    #3 $monitoron;
    #30 $display("sum %0d", sum);
    $finish(0);
  end
endmodule
// v is 0, 1, 2, 2, 2 at the ticks at 5, 15, 25, 35 and 45.
// CHECK: {{^}}0 v 0 {{.*$}}
// CHECK-NEXT: {{^}}40 v 1 {{.*$}}
// CHECK-NEXT: {{^}}45 v 1 {{.*$}}
// CHECK-NEXT: {{^}}50 v 2 {{.*$}}
// CHECK-NEXT: sum
