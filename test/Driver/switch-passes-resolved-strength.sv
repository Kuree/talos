// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 28.8, 28.12.1, 28.13, 28.14: a pass device passes the value
// of the net at its input. A supply drive dominates a strong one there, and
// the weaker one does not come back when the device reduces both to the same
// strength. A net between two devices blocks what it dominates as well.
module switch_passes_resolved_strength;
  reg g = 1, x = 1'bx;
  wire n, a, b, c, d, e;
  assign (strong0, strong1) n = 1;
  assign (supply0, supply1) n = 0;
  nmos (a, n, g);
  nmos (b, n, 1'b1);
  tranif1 (c, n, g);
  rtran (d, n);
  rnmos (e, n, g);

  // The strong 1 behind ground does not reach the far side.
  supply0 gnd;
  wire near, far;
  assign near = 1;
  tran (near, gnd);
  tran (gnd, far);

  // An unknown control passes the dominating value or nothing.
  wire maybe;
  nmos (maybe, n, x);

  // So does a switch without any supply drive: the pull 1 that a strong 0
  // dominates in front of it is not even a possible value behind it.
  wire front, back;
  assign (strong0, strong1) front = 0;
  assign (pull0, pull1) front = 1;
  assign (pull0, pull1) back = 0;
  wire side;
  assign (pull0, pull1) side = 1;
  tran (side, front);
  nmos (back, front, x);

  // Wired logic decides before the switch.
  wand w;
  wire v;
  assign w = 1;
  assign w = 0;
  tran (v, w);

  // A strong 0 on a wand meets an x that can be a supply 1, so the wand is x.
  // Behind the switch both sides are strong. The 0 is not certain there either
  // and does not win against another strong 1.
  wand mixed;
  wire behind;
  assign mixed = 0;
  assign (weak0, supply1) mixed = x;
  assign behind = 1;
  nmos (behind, mixed, 1'b1);

  // A small trireg shares the large charge of another one while a switch joins
  // them, and has it at its own strength afterwards (6.6.4.1, Figure 6-3).
  reg on = 1, join_ = 1;
  trireg (large) large_cap;
  trireg (small) small_cap;
  wire source = x === 1'bx;
  tranif1 (source, large_cap, on);
  tranif1 (large_cap, small_cap, join_);

  initial begin
    #1 $display("%v %v %v %v %v %v", n, a, b, c, d, e);
    $display("%b %b", mixed, behind);
    $display("%v %v %v", near, gnd, far);
    $display("%v %v", maybe, v);
    $display("%v %v %b", side, front, back);
    g = 0;
    #1 $display("%v %v %v %v", a, b, c, e);
    force n = 1;
    g = 1;
    #1 $display("%v %v %v", a, c, d);
    $display("%v %v", large_cap, small_cap);
    on = 0;
    #1 $display("%v %v", large_cap, small_cap);
    join_ = 0;
    #1 $display("%v %v", large_cap, small_cap);
  end
endmodule

// CHECK: Su0 St0 St0 St0 Pu0 Pu0
// CHECK-NEXT: x x
// CHECK-NEXT: StX Su0 St0
// CHECK: StL St0
// CHECK: St0 St0 0
// CHECK: HiZ St0 HiZ HiZ
// CHECK: St1 St1 Pu1
// CHECK-NEXT: St1 St1
// CHECK-NEXT: La1 La1
// CHECK-NEXT: La1 Sm1
