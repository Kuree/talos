// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3: the value of a wire with one driver tells its
// strength, also beside an argument that calls a function. So the monitor does not
// report the wire as one whose strength can change alone.
module top;
  bit clk;
  int count, index;
  wire w = 1'b1;
  function automatic bit first(int x);
    return x[0];
  endfunction
  always #1 clk = !clk;
  always @(posedge clk) count <= count + 1;
  initial begin
    $monitor("%0d %v %b", $time, w, first(index));
    #100 index = 1;
    #100 $display("%0d", count);
    $finish(0);
  end
endmodule

// IR: simulation.monitor.current
// IR-NOT: simulation.monitor.read
// IR: simulation.monitor.changed
// CHECK: {{^}}0 St1 0
// CHECK-NEXT: {{^}}100 St1 1
// CHECK-NEXT: {{^}}100{{$}}
