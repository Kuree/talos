// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The ref names the enable in the instance selected by v (13.5.2, 25.9).
interface it;
  bit go = 1;
endinterface
module top;
  bit c;
  int n;
  it bus();
  virtual it v;
  task automatic flip(ref bit b);
    b = !b;
  endtask
  initial v = bus;
  always #2 c = !c;
  always @(negedge c) begin
    n++;
    flip(v.go);
  end
  always @(posedge c) $display("%0d", $past(n, 1, bus.go));
  initial #27 $finish(0);
endmodule

// CHECK:      0
// CHECK-NEXT: 0
// CHECK-NEXT: 0
// CHECK-NEXT: 2
// CHECK-NEXT: 2
// CHECK-NEXT: 4
// CHECK-NEXT: 4
