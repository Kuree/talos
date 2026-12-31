// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.ts && %t.ts | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// One wait-read table covers value-change functions ($rose/$fell/$changed/
// $stable), $sampled through const ref, $sampled(e.triggered), automatic
// variables, and #1step clocking inputs (15.5.3, 16.5.1, 16.9.3).
module top;
  typedef struct packed { logic [69:0] hi; bit [1:0] lo; } pstruct_t;
  bit clk, a;
  logic [129:0] wide = 0;
  pstruct_t ps = 0;
  clocking cb @(posedge clk);
    default input #1step;
    input a;
  endclocking
  default clocking dcb @(posedge clk); endclocking

  function automatic bit ref_fn(const ref bit v); return v; endfunction
  function automatic bit forward(const ref bit v); return ref_fn(v); endfunction
  function automatic logic ref_wide(const ref logic [129:0] v);
    return v[129];
  endfunction

  bit [3:0] vc_comb, vc_star;
  bit vc_wide, vc_ps;
  // NAMES: always_comb {history top.a, history top.a, history top.a, history top.a, sample top.a}
  always_comb vc_comb = {$rose(a), $fell(a), $changed(a), $stable(a)};
  // NAMES-NEXT: @* {history top.a, history top.a, history top.a, history top.a, sample top.a}
  always @* vc_star = {$rose(a), $fell(a), $changed(a), $stable(a)};
  // NAMES-NEXT: always_comb {history top.wide, sample top.wide}
  always_comb vc_wide = $changed(wide);
  // NAMES-NEXT: always_comb {history top.ps, sample top.ps}
  always_comb vc_ps = $rose(ps);

  bit sr_comb, sr_latch, sr_star;
  logic sr_wide;
  // NAMES-NEXT: always_comb {sample top.a}
  always_comb sr_comb = $sampled(ref_fn(a));
  // NAMES-NEXT: always_latch {sample top.a}
  always_latch sr_latch = $sampled(forward(a));
  // NAMES-NEXT: @* {sample top.a}
  always @* sr_star = $sampled(ref_fn(a));
  // NAMES-NEXT: always_comb {sample top.wide<129+1>}
  always_comb sr_wide = $sampled(ref_wide(wide));

  event e;
  int ev_comb, ev_star;
  // NAMES-NEXT: always_comb {trigger top.e}
  always_comb if ($sampled(e.triggered)) ev_comb++;
  // NAMES-NEXT: @* {trigger top.e}
  always @* if ($sampled(e.triggered)) ev_star++;

  bit cb_comb, cb_star;
  // NAMES-NEXT: always_comb {top.cb.a.$sampled}
  always_comb cb_comb = $sampled(cb.a);
  // NAMES-NEXT: @* {top.cb.a.$sampled}
  always @* cb_star = $sampled(cb.a);

  int auto_s, auto_d;
  // NAMES-NEXT: @* {top.run_auto.local_v}
  // NAMES-NEXT: @* {top.run_auto.local_v}
  task automatic run_auto();
    int local_v = 0;
    fork
      forever @* auto_s = $sampled(local_v);
      forever @* auto_d = local_v;
      begin
        #1 local_v = 7; #0 $display("auto %0d %0d", auto_s, auto_d);
        #1 local_v = 8; #0 $display("auto %0d %0d", auto_s, auto_d);
      end
    join_any
    disable fork;
  endtask

  initial begin
    #1 a = 1; wide = 130'd1 << 129; ps = '{hi: 70'd0, lo: 2'b01};
    #1 #0 $display("t2 vc=%b/%b/%b/%b sr=%b%b%b%b",
                   vc_comb, vc_star, vc_wide, vc_ps,
                   sr_comb, sr_latch, sr_star, sr_wide);
    #1 clk = 1;
    $strobe("t3 cb=%b%b", cb_comb, cb_star);
    #1 #0 $display("t4 vc=%b/%b/%b/%b", vc_comb, vc_star, vc_wide, vc_ps);
    #1 a = 0; wide = 0; ps = 0; clk = 0;
    #1 #0 $display("t6 vc=%b/%b/%b/%b sr=%b%b%b%b",
                   vc_comb, vc_star, vc_wide, vc_ps,
                   sr_comb, sr_latch, sr_star, sr_wide);
    #1 clk = 1;
    $strobe("t7 cb=%b%b", cb_comb, cb_star);
    #1 ->e;
    #1 $display("ev1 %0d %0d", ev_comb, ev_star);
    #1 ->e;
    #1 $display("ev2 %0d %0d", ev_comb, ev_star);
    run_auto();
    $finish(0);
  end
endmodule

// CHECK: t2 vc=1010/1010/1/1 sr=1111
// CHECK-NEXT: t3 cb=11
// CHECK-NEXT: t4 vc=0001/0001/0/0
// CHECK-NEXT: t6 vc=0110/0110/1/0 sr=0000
// CHECK-NEXT: t7 cb=00
// CHECK-NEXT: ev1 1 1
// CHECK-NEXT: ev2 2 2
// CHECK-NEXT: auto 7 7
// CHECK-NEXT: auto 8 8
