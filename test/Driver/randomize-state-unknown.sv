// RUN: talos -O0 %s -o %t && not --status=19 %t 2>&1 | FileCheck %s --implicit-check-not='error:'
// RUN: talos -O3 %s -o %t && not --status=19 %t 2>&1 | FileCheck %s --implicit-check-not='error:'
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && not --status=19 %t 2>&1 | FileCheck %s --implicit-check-not='error:'

// IEEE 1800-2023 18.3, 18.6.3, 18.8. State must be two-state when
// used. Each place reports once, but every invalid call fails. Neither
// a disabled block nor a conversion to bit passes an X/Z to the solver.
module top;
  typedef bit [3:0] nibble;
  class C;
    rand logic [3:0] x, y;
    logic [3:0] v;
    constraint by_state { x == v; }
    constraint by_frozen { x == y; }
    constraint converted { x == nibble'(y); }
  endclass
  C c = new;
  initial begin
    int ok;
    c.x = 11;
    c.y = 4'b1xz1;
    c.y.rand_mode(0);
    c.by_frozen.constraint_mode(0);
    repeat (2) begin
      c.v = 4'b0x01;
      ok = c.randomize();
      $display("X %0d %h", ok, c.x);
      c.v = 4'b0z01;
      ok = c.randomize();
      $display("Z %0d %h", ok, c.x);
    end
    c.v = 9;
    ok = c.randomize();
    $display("known %0d %h %b", ok, c.x, c.y);
    c.by_frozen.constraint_mode(1);
    repeat (2) begin
      ok = c.randomize();
      $display("frozen %0d %h %b", ok, c.x, c.y);
    end
    c.y.rand_mode(1);
    ok = c.randomize();
    $display("active %0d %h %h", ok, c.x, c.y);
    // A different known bit can decide != even though v is not legal.
    c.v = 4'b1xxz;
    ok = std::randomize() with { c.v != 0; };
    $display("mismatch %0d", ok);
  end
endmodule
// CHECK-DAG: randomize-state-unknown.sv:13:{{[0-9]+}}: error: constraint state contains X or Z
// CHECK-DAG: randomize-state-unknown.sv:14:{{[0-9]+}}: error: constraint state contains X or Z
// CHECK-DAG: randomize-state-unknown.sv:45:{{[0-9]+}}: error: constraint state contains X or Z
// CHECK: X 0 b
// CHECK-NEXT: Z 0 b
// CHECK-NEXT: X 0 b
// CHECK-NEXT: Z 0 b
// CHECK-NEXT: known 1 9 1xz1
// CHECK-NEXT: frozen 0 9 1xz1
// CHECK-NEXT: frozen 0 9 1xz1
// CHECK-NEXT: active 1 9 9
// CHECK-NEXT: mismatch 0
