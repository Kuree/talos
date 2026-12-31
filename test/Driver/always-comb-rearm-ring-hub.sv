// RUN: talos -O0 %s -o %t.o0 && %t.o0 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 -DOSCILLATE %s -o %t.osc && not --status=25 %t.osc --converge-limit=4000 2>&1 | FileCheck %s --check-prefix=OSC

// IEEE 1800-2023 4.4.2, 4.7, 9.2.2.2.1, 9.4.2: rings of three processes and
// overlapping pairs sharing a hub settle via the general Active re-arm plan,
// while a true three-process inversion ring still reports non-convergence.
`ifdef OSCILLATE
module top;
  bit [7:0] a[$] = {0}, b[$] = {0}, c[$] = {0};
  bit en;
  always_comb begin a[0] = 2; if (en && c[0] != 15) a[0] = 11; end
  always_comb begin b[0] = 4; if (en && a[0] == 11) b[0] = 13; end
  always_comb begin c[0] = 6; if (en && b[0] == 13) c[0] = 15; end
  initial begin #1 en = 1; #1 $finish(0); end
  // OSC: error: the design did not converge
endmodule
`else
module top;
  // Three-process queue ring.
  bit [7:0] qa[$] = {0}, qb[$] = {0}, qc[$] = {0};
  bit [7:0] pq, qq, rq;
  // Three-process packed scalar ring.
  bit [7:0] sa, sb, sc, ps, qs, rs;
  // Overlapping pairs sharing a hub (reals in queues).
  real ha[$] = {0.0}, hb[$] = {0.0}, hc[$] = {0.0};
  real hab, hac, hba, hca;
  bit en;

  always_comb begin qa[0] = 2; if (en) qa[0] = 11; pq = qc[0]; end
  always_comb begin qb[0] = 4; if (en) qb[0] = 13; qq = qa[0]; end
  always_comb begin qc[0] = 6; if (en) qc[0] = 15; rq = qb[0]; end

  always_comb begin sa = 2; if (en) sa = 11; ps = sc; end
  always_comb begin sb = 4; if (en) sb = 13; qs = sa; end
  always_comb begin sc = 6; if (en) sc = 15; rs = sb; end

  always_comb begin ha[0] = 2.0; if (en) ha[0] = 11.0; hab = hb[0]; hac = hc[0]; end
  always_comb begin hb[0] = 4.0; if (en) hb[0] = 13.0; hba = ha[0]; end
  always_comb begin hc[0] = 6.0; if (en) hc[0] = 15.0; hca = ha[0]; end

  initial begin
    #1 en = 1;
    #1 $display("qring=%0d %0d %0d:%0d %0d %0d", qa[0], qb[0], qc[0], pq, qq, rq);
       $display("sring=%0d %0d %0d:%0d %0d %0d", sa, sb, sc, ps, qs, rs);
       $display("hub=%0.0f %0.0f %0.0f:%0.0f %0.0f %0.0f %0.0f",
                ha[0], hb[0], hc[0], hab, hac, hba, hca);
    en = 0;
    #1 $display("qring0=%0d %0d %0d:%0d %0d %0d", qa[0], qb[0], qc[0], pq, qq, rq);
       $display("sring0=%0d %0d %0d:%0d %0d %0d", sa, sb, sc, ps, qs, rs);
       $display("hub0=%0.0f %0.0f %0.0f:%0.0f %0.0f %0.0f %0.0f",
                ha[0], hb[0], hc[0], hab, hac, hba, hca);
    $finish(0);
  end

  // CHECK: qring=11 13 15:15 11 13
  // CHECK-NEXT: sring=11 13 15:15 11 13
  // CHECK-NEXT: hub=11 13 15:13 15 11 11
  // CHECK-NEXT: qring0=2 4 6:6 2 4
  // CHECK-NEXT: sring0=2 4 6:6 2 4
  // CHECK-NEXT: hub0=2 4 6:4 6 2 2
endmodule
`endif
