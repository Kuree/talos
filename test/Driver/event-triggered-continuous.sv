// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 10.3, 15.5.3: assign y = e.triggered and a port connection
// to e.triggered become 1 when e is triggered and return to 0 in the next time
// step, while @(negedge e.triggered) and wait (!e.triggered) do not react to
// the 1->0 drop at the end of a time step.

module child(input bit p);
  int rises = 0, falls = 0;
  always @(posedge p) rises++;
  always @(negedge p) falls++;
endmodule

module top;
  event e, nb, p_ev;
  wire y;
  wire ynb = nb.triggered;
  bit v, clk, py;
  int yr = 0, yf = 0, vr = 0, neg_woke = 0, wait_not_woke = 0;
  int pr = 0, pf = 0;

  always #5 clk = ~clk;
  always @(posedge clk) if ($time <= 25) ->p_ev;
  assign py = p_ev.triggered;
  always @(posedge py) pr++;
  always @(negedge py) pf++;

  initial begin
    #5 ->e;
    #0 #0 $display("t5 y=%b v=%b p=%b", y, v, u.p);
    #5 #0 $display("t10 y=%b v=%b p=%b yr=%0d yf=%0d vr=%0d pr=%0d pf=%0d",
                y, v, u.p, yr, yf, vr, u.rises, u.falls);
    ->>nb;
    $strobe("nb10 ynb=%b", ynb);
    #25 $display("nb35 ynb=%b neg=%0d wait_not=%0d pr=%0d pf=%0d py=%b",
                 ynb, neg_woke, wait_not_woke, pr, pf, py);
    $finish(0);
  end

  assign y = e.triggered;
  assign v = e.triggered;
  child u(e.triggered);

  always @(posedge y) yr++;
  always @(negedge y) if ($time > 0) yf++;
  always @(posedge v) vr++;
  always @(negedge e.triggered) neg_woke++;
  initial begin
    #5 #0 wait (!e.triggered);
    wait_not_woke++;
  end
endmodule

// CHECK: t5 y=1 v=1 p=1
// CHECK-NEXT: t10 y=0 v=0 p=0 yr=1 yf=1 vr=1 pr=1 pf=1
// CHECK-NEXT: nb10 ynb=1
// CHECK-NEXT: nb35 ynb=0 neg=0 wait_not=0 pr=3 pf=3 py=0
