// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface bus;
  bit go = 1, pad;
  modport writer(output .pair({pad,go}));
endinterface
module top;
  bus u();
  virtual bus.writer v;
  bit clk;
  int n = 3;
  initial begin
    v = u;
    repeat (5) begin
      #1 clk = 1;
      #1 clk = 0;
      n++;
      v.pair = n[0];
    end
  end
  always @(posedge clk) $display("%0d", $past(n, 1, u.go));
endmodule

// CHECK: 3
// CHECK-NEXT: 3
// CHECK-NEXT: 3
// CHECK-NEXT: 5
// CHECK-NEXT: 5
