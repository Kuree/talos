// RUN: talos --std=1800-2023 -emit-talos %s | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=IR
// RUN: talos -O0 %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t --seed=7 | FileCheck %s
// REQUIRES: compiled-sampler

// IEEE 1800-2023 18.5.11, 18.14: a later-stage failure after a non-power-of-two
// function-argument stage keeps the draws consumed by the earlier stage so
// consecutive randomize() calls are independent and inlined/staged forms
// produce the exact same sequence across all modes and tiers.

// IR: %[[ASSIGN:[^,]+]], %[[SUCC:[^,]+]], %[[NEXT:[^,]+]], %[[REM:[^,]+]], %[[COMP:[^ ]+]] = simulation.random.function_stage
// IR: cf.cond_br %[[SUCC]], ^[[ACC:bb[0-9]+]], ^[[FAIL:bb[0-9]+]]
// IR: ^[[FAIL]]:
// IR: simulation.managed.store %[[NEXT]]

module top;
  class Inlined;
    rand bit [7:0] a, b;
    function automatic bit [7:0] f(bit [7:0] x);
      return x;
    endfunction
    constraint c { a < 129; b == f(a); b < 64; }
  endclass

  class Staged;
    rand bit [7:0] a, b;
    function automatic bit [7:0] f(bit [7:0] x);
      int k = 0;
      while (k < x) begin
        if (k < 256) k = k + 1;
        else k = k + 2;
      end
      return k[7:0];
    endfunction
    constraint c { a < 129; b == f(a); b < 64; }
  endclass

  class RealStaged;
    rand real r;
    rand bit [7:0] a, b;
    function automatic bit [7:0] f(bit [7:0] x);
      int k = 0;
      while (k < x) begin
        if (k < 256) k = k + 1;
        else k = k + 2;
      end
      return k[7:0];
    endfunction
    constraint c { r >= 0.0; r <= 1.0; a < 129; b == f(a); b < 64; }
  endclass

  initial begin
    automatic Inlined i_obj = new;
    automatic Staged s_obj = new;
    automatic RealStaged r_obj = new;
    automatic int ok = 0, bad = 0, ff = 0, nf = 0, prev_fail = 0;
    automatic int r_ok = 0, r_bad = 0;
    automatic bit [7:0] pa, pb;
    automatic int ri, rs;
    i_obj.srandom(7);
    s_obj.srandom(7);
    r_obj.srandom(31);
    for (int i = 0; i < 1024; i++) begin
      pa = i_obj.a;
      pb = i_obj.b;
      ri = i_obj.randomize();
      rs = s_obj.randomize();
      if (ri != rs || i_obj.a != s_obj.a || i_obj.b != s_obj.b)
        bad++;
      if (ri) begin
        ok++;
        if (i_obj.a >= 64 || i_obj.b != i_obj.a)
          bad++;
        if (i > 0 && prev_fail)
          nf++;
        prev_fail = 0;
      end else begin
        if (i_obj.a != pa || i_obj.b != pb)
          bad++;
        if (i > 0 && prev_fail) begin
          nf++;
          ff++;
        end
        prev_fail = 1;
      end
    end
    for (int i = 0; i < 256; i++) begin
      if (r_obj.randomize()) begin
        r_ok++;
        if (r_obj.r < 0.0 || r_obj.r > 1.0 || r_obj.a >= 64 || r_obj.b != r_obj.a)
          r_bad++;
      end
    end
    $display("main ok_range=%0d ff_range=%0d bad=%0d real ok_range=%0d bad=%0d",
             ok >= 450 && ok <= 570,
             ff * 100 < nf * 60,
             bad,
             r_ok >= 90 && r_ok <= 165,
             r_bad);
  end
endmodule

// CHECK: main ok_range=1 ff_range=1 bad=0 real ok_range=1 bad=0
