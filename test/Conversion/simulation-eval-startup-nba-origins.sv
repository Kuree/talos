// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2> %t.diag
// RUN: FileCheck %s < %t.diag
// RUN: FileCheck %s --check-prefix=CLOSED < %t.diag

// Only an initial procedure's first activation, before any suspension, runs
// before the eval coordinator first runs (IEEE 1800-2023 9.2, 9.2.1, 4.5).
// The NBAs of `r0` and `r6` are the only such NBAs here: a loop or branch
// inside that activation does not suspend. Each other initial can run its NBA
// after generated owners staged theirs: after `#0` (an Inactive resumption),
// after a task call that may suspend, after a DPI import call (directly or
// through a function), after a class method call, or from a function that is
// also called after `#0`. A program's initial procedure is scheduled in the
// Reactive region (24.3.1). Their roots keep a missing generated origin,
// which keeps the clocked owner a runtime checkpoint (4.6(b), 10.4.2). The
// forever loop repeats its NBA after each resumption, so `r4` has no startup
// origin either. The intra-assignment delay makes `r5` a dynamic root outside
// the static plan.
// CHECK-DAG: talos NBA missing generated origin: root=1 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 57]]:
// CHECK-DAG: talos NBA missing generated origin: root=2 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 60]]:
// CHECK-DAG: talos NBA missing generated origin: root=3 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 63]]:
// CHECK-DAG: talos NBA missing generated origin: root=6 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 75]]:
// CHECK-DAG: talos NBA missing generated origin: root=7 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 79]]:
// CHECK-DAG: talos NBA missing generated origin: root=8 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 18]]:
// CHECK-DAG: talos NBA missing generated origin: root=9 {{.*}}simulation-eval-startup-nba-origins.sv":[[# @LINE + 92]]:
// CHECK: talos NBA startup origins: origins=2 roots=2
// The clocked owner still checkpoints, but the roots of `r0` (0) and `r6` (5)
// are closed.
// CHECK: talos eval checkpoint admission: body={{.*}} reason=runtime-nba-owner {{.*}} wide-roots={{(.*,)?}}0:128:1:1:
// CLOSED: talos eval checkpoint admission: body={{.*}} reason=runtime-nba-owner {{.*}} wide-roots={{(.*,)?}}5:128:1:1:
module startup_nba_origins;
  logic clk = 0;
  logic [127:0] r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10;
  import "DPI-C" function void ext();
  task automatic pause();
    #0;
  endtask
  function automatic void helper();
    ext();
  endfunction
  function automatic void put9();
    r9 <= '0;
  endfunction
  class C;
    virtual function void f();
    endfunction
  endclass
  always #5 clk = ~clk;
  always @(posedge clk) begin
    r0 <= r0 + 1;
    r0[3:0] <= 4'h0;
    r1 <= r1 + 1;
    r1[3:0] <= 4'h0;
    r2 <= r2 + 1;
    r2[3:0] <= 4'h0;
    r3 <= r3 + 1;
    r3[3:0] <= 4'h0;
    r4 <= r4 + 1;
    r4[3:0] <= 4'h0;
    r5 <= r5 + 1;
    r5[3:0] <= 4'h0;
    r6 <= r6 + 1;
    r6[3:0] <= 4'h0;
    r7 <= r7 + 1;
    r7[3:0] <= 4'h0;
    r8 <= r8 + 1;
    r8[3:0] <= 4'h0;
    r9 <= r9 + 1;
    r9[3:0] <= 4'h0;
    r10 <= r10 + 1;
    r10[3:0] <= 4'h0;
  end
  initial r0 <= '0;
  initial begin
    #0;
    r1 <= '0;
  end
  initial begin
    pause();
    r2 <= '0;
  end
  initial begin
    ext();
    r3 <= '0;
  end
  initial forever begin
    r4 <= '0;
    @(negedge clk);
  end
  initial r5 <= #1 '0;
  initial
    for (int i = 0; i < 2; i++)
      if (i == 1)
        r6 <= '0;
  initial begin
    helper();
    r7 <= '0;
  end
  initial begin
    static C c = new;
    c.f();
    r8 <= '0;
  end
  initial begin
    put9();
    #0;
    put9();
  end
  initial begin
    #26;
    $display("%h %h %h %h %h %h %h %h %h %h %h", r0, r1, r2, r3, r4, r5, r6, r7,
             r8, r9, r10);
    $finish;
  end
endmodule
program prog;
  initial startup_nba_origins.r10 <= '0;
endprogram
