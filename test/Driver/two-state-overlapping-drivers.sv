// RUN: talos -O0 --two-state %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %s -o %t.vf && %t.vf | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Overlapping destinations in one continuous assignment ({b, b} and
// {b[2:1], b[1:0]}) count as multiple drivers under --two-state.
module top;
  bit e = 0;
  wire w_dup;
  tri1 t1_dup;
  wand wa_dup;
  wire [2:0] w_ov;
  tri1 [2:0] t1_ov;
  wand [2:0] wa_ov;

  assign {w_dup, w_dup} = e ? 2'b1z : 2'bz1;
  assign {t1_dup, t1_dup} = e ? 2'b0z : 2'bz1;
  assign {wa_dup, wa_dup} = e ? 2'b1z : 2'bz1;
  assign {w_ov[2:1], w_ov[1:0]} = e ? 4'b10z1 : 4'b01z0;
  assign {t1_ov[2:1], t1_ov[1:0]} = e ? 4'b10z1 : 4'b01z0;
  assign {wa_ov[2:1], wa_ov[1:0]} = e ? 4'b11z1 : 4'b01z1;

  initial begin
    #1 $display("e0 %b%b%b %b %b %b", w_dup, t1_dup, wa_dup, w_ov, t1_ov, wa_ov);
    // CHECK: e0 111 010 010 011
    e = 1;
    #1 $display("e1 %b%b%b %b %b %b", w_dup, t1_dup, wa_dup, w_ov, t1_ov, wa_ov);
    // CHECK: e1 101 101 101 111
    $finish;
  end
endmodule
