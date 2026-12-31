// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=TWOSTATE
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// Joined trireg nets share the larger charge strength even with nonzero decay
// delays, and when one trireg decays only that trireg loses its value while
// joined triregs keep theirs (IEEE 1800-2023 6.6.4.1, 6.6.4.2, 28.16.2).

`timescale 1ns/1ns
module top;
  // 1. Startup sharing with nonzero decay times.
  trireg (large) #(0, 0, 90) init_l;
  trireg (small) #(0, 0, 90) init_s;
  wire init_w;
  tran (init_l, init_s);
  tran (init_w, init_s);

  // 2. Figure 6-3 sharing with nonzero decay times.
  bit drive = 1, link = 1;
  wire src = 1'b1;
  trireg (large) #(0, 0, 90) fig_l;
  trireg (small) #(0, 0, 90) fig_s;
  tranif1 (fig_l, src, drive);
  tranif1 (fig_s, fig_l, link);

  // 3. Small trireg decays while joined to large trireg (small delayed only).
  bit en_s = 1;
  trireg (small) #(0, 0, 4) dec_s;
  trireg (large) dec_l;
  wire dec_w;
  bufif1 (dec_s, 1'b1, en_s);
  tran (dec_s, dec_l);
  tran (dec_s, dec_w);

  // 4. Large trireg decays while joined to small trireg.
  bit en_l = 1;
  trireg (large) #(0, 0, 4) rev_l;
  trireg (small) rev_s;
  wire rev_w;
  bufif1 (rev_l, 1'b1, en_l);
  tran (rev_l, rev_s);
  tran (rev_l, rev_w);

  // 5. Decayed trireg re-charged by charge sharing schedules a fresh decay.
  bit en_r = 1, join_r = 0;
  trireg (large) #(0, 0, 90) ref_l;
  trireg (small) #(0, 0, 4) ref_s;
  bufif1 (ref_l, 1'b1, en_r);
  tranif1 (ref_s, ref_l, join_r);

  initial begin
    #1 $display("init %b%b%b %v %v %v", init_l, init_s, init_w, init_l, init_s,
                init_w);
    #4 $display("fig0 %v %v", fig_l, fig_s);
    drive = 0;
    en_s = 0;
    en_l = 0;
    en_r = 0;
    #1 $display("cap %b%b%b %v %v %v | %b%b%b %v %v %v | %v %v",
                dec_s, dec_l, dec_w, dec_s, dec_l, dec_w,
                rev_l, rev_s, rev_w, rev_l, rev_s, rev_w, fig_l, fig_s);
    #5 $display("dec %b%b%b %v %v %v | %b%b%b %v %v %v",
                dec_s, dec_l, dec_w, dec_s, dec_l, dec_w,
                rev_l, rev_s, rev_w, rev_l, rev_s, rev_w);
    link = 0;
    #1 $display("fig1 %v %v", fig_l, fig_s);
    link = 1;
    #1 $display("fig2 %v %v", fig_l, fig_s);
    link = 0;
    #1 $display("fig3 %v %v", fig_l, fig_s);
    join_r = 1;
    #1 $display("rech %b %v", ref_s, ref_s);
    #5 $display("redec %b %v", ref_s, ref_s);
  end
endmodule

// CHECK:      init xxx LaX LaX LaX
// CHECK-NEXT: fig0 St1 St1
// CHECK-NEXT: cap 111 La1 La1 La1 | 111 La1 La1 La1 | La1 La1
// CHECK-NEXT: dec x11 SmX La1 La1 | x1x LaX Sm1 LaX
// CHECK-NEXT: fig1 La1 Sm1
// CHECK-NEXT: fig2 La1 La1
// CHECK-NEXT: fig3 La1 Sm1
// CHECK-NEXT: rech 1 La1
// CHECK-NEXT: redec x SmX

// TWOSTATE:      init 000 La0 La0 La0
// TWOSTATE-NEXT: fig0 St1 St1
// TWOSTATE-NEXT: cap 111 La1 La1 La1 | 111 La1 La1 La1 | La1 La1
// TWOSTATE-NEXT: dec 011 Sm0 La1 La1 | 010 La0 Sm1 La0
// TWOSTATE-NEXT: fig1 La1 Sm1
// TWOSTATE-NEXT: fig2 La1 La1
// TWOSTATE-NEXT: fig3 La1 Sm1
// TWOSTATE-NEXT: rech 1 La1
// TWOSTATE-NEXT: redec 0 Sm0
