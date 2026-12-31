// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A monitor that reads a past value or a clocking input displays when a tick of
// the clocking event changes that value, and in no other time step, although
// each evaluation draws another number. A new sample shows at once in the
// clocking input, and in the past value from the next time step on
// (IEEE 1800-2023 14.13, 16.9.3, 18.13.1, 21.2.3).
module top;
  bit clk, v, w, other;
  clocking cb @(posedge clk);
    input w;
  endclocking
  function automatic int unsigned draw();
    return $urandom();
  endfunction
  initial begin
    $fmonitor(1, "%0t past %b %h", $time, $past(v, 1, , @(posedge clk)),
              draw());
    $fmonitor(1, "%0t input %b %h", $time, cb.w, draw());
    #1 v = 1;
    w = 1;
    #1 clk = 1;
    #1 other = !other;
    #1 clk = 0;
    #1 clk = 1;
    #1 other = !other;
    #1 $display("done");
    $finish(0);
  end
endmodule
// CHECK: {{^}}0 past 0 {{.*$}}
// CHECK-NEXT: {{^}}0 input 0 {{.*$}}
// CHECK-NEXT: {{^}}2 input 1 {{.*$}}
// CHECK-NEXT: {{^}}3 past 1 {{.*$}}
// CHECK-NEXT: done
