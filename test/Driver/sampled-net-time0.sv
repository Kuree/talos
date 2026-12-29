// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 16.5.1, 6.8 Table 6-7: at time 0, $sampled of any net is
// the default value of its data type, not Z or a pull/supply/driven value.
// CHECK: t0 x x x x x x x x 1 x
// CHECK: ts x x x x x x x x 1 x
// CHECK: t1 1 z 0 1 0 1 1 x 1 1
// TWO: t0 0 0 0 0 0 0 0 0 1 0
// TWO: ts 0 0 0 0 0 0 0 0 1 0
// TWO: t1 1 0 0 1 0 1 1 0 1 1

module sub(input wire logic p, output logic o);
  assign o = p;
  initial #0 if ($sampled(p) !== 1'bx) $fatal(1, "port sampled %b", $sampled(p));
endmodule

module top;
  wire logic w = 1'b1;
  wire logic u;
  supply0 s0;
  supply1 s1;
  tri0 t0;
  tri1 t1;
  logic v_from_w = $sampled(w);
  logic v_init = 1'b1;
  logic v_assign;
  assign v_assign = 1'b1;
  wire logic o;
  sub u_sub(.p(w & 1'b1), .o(o));

  initial begin
    #0 $display("t0 %b %b %b %b %b %b %b %b %b %b",
                $sampled(w), $sampled(u), $sampled(s0), $sampled(s1),
                $sampled(t0), $sampled(t1), $sampled(u_sub.p),
                v_from_w, $sampled(v_init), $sampled(v_assign));
    $strobe("ts %b %b %b %b %b %b %b %b %b %b",
            $sampled(w), $sampled(u), $sampled(s0), $sampled(s1),
            $sampled(t0), $sampled(t1), $sampled(u_sub.p),
            v_from_w, $sampled(v_init), $sampled(v_assign));
    #1 $display("t1 %b %b %b %b %b %b %b %b %b %b",
                $sampled(w), $sampled(u), $sampled(s0), $sampled(s1),
                $sampled(t0), $sampled(t1), $sampled(u_sub.p),
                v_from_w, $sampled(v_init), $sampled(v_assign));
    $finish(0);
  end
endmodule
