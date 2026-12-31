// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s

module child(ref bit enabled);
endmodule
module top;
  bit clk, go = 1;
  int n;
  child u(go);
  always @(posedge clk)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d", $past($past(n+i, 1, go), 1, top.go),
               $past($past(n+i, 1, go && n >= 0), 1, u.enabled && top.n >= 0));
  initial repeat (7) begin
    #1 clk = 1;
    #1 clk = 0;
    n++;
    go = !go;
  end
endmodule

// CHECK-COUNT-5: 0 0
// CHECK-NEXT: 2 2
// CHECK-NEXT: 2 2
