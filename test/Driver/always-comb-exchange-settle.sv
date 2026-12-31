// RUN: talos -O0 %s -o %t.o0 && %t.o0 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 -DOSCILLATE %s -o %t.osc && not --status=25 %t.osc --converge-limit=4000 2>&1 | FileCheck %s --check-prefix=OSC

// IEEE 1800-2023 4.4.2, 4.7, 9.2.2.2.1, 9.4.2: two always_comb blocks that
// exchange defaults and overrides through scalars, two queues, associative
// arrays, or a net view have a legal settling order where one delays rearming
// until the peer's stores finish, while edge listeners still see the rises,
// subsequent changes still wake the peers, and true oscillations still fail.
`ifdef OSCILLATE
module top;
  bit q[$] = {0}, r[$] = {0};
  always_comb begin
    q[0] = 0;
    if (!r[0]) q[0] = 1;
  end
  always_comb begin
    r[0] = 0;
    if (q[0]) r[0] = 1;
  end
  initial #1 $finish(0);
  // OSC: error: the design did not converge
endmodule
`else
module top;
  typedef union packed { bit [71:0] b; logic [71:0] raw; } U;
  typedef union packed { bit b; logic raw; } B;

  // Periodic clock exercises compiled coordinator alongside runtime-owned peers.
  bit clk;
  int ticks;
  always #5 clk = !clk;
  always_ff @(posedge clk) ticks <= ticks + 1;

  // Both peers watch queue elements.
  B e1;
  bit [7:0] x1, y1, z1;
  bit q1[$] = {0}, r1[$] = {0};
  bit on1, sx1, sy1;
  always_comb begin
    x1 = 2;
    if (e1.b | q1[0]) x1 = 11;
    z1 = y1;
  end
  always_comb begin
    y1 = 4;
    if (on1 && e1.b && x1 != 0 && !r1[0]) y1 = 13;
  end
  always @(posedge x1[0]) sx1 = 1;
  always @(posedge y1[0]) sy1 = 1;

  // 1-bit scalar exchange with queue element and union view.
  B e2;
  bit x2, y2, z2;
  bit q2[$] = {0};
  bit on2, sx2, sy2;
  always_comb begin
    x2 = 0;
    if (e2.b | q2[0]) x2 = 1;
    z2 = y2;
  end
  always_comb begin
    y2 = 0;
    if (on2 && e2.b && x2 != 0) y2 = 1;
  end
  always @(posedge x2) sx2 = 1;
  always @(posedge y2) sy2 = 1;

  // Packed union net view.
  U e3;
  wire U n3 = e3;
  bit [7:0] x3, y3, z3;
  bit q3[$] = {0};
  bit on3;
  always_comb begin
    x3 = 2;
    if (n3.b[65] | q3[0]) x3 = 11;
    z3 = y3;
  end
  always_comb begin
    y3 = 4;
    if (on3 && n3.b[65] && x3 != 0) y3 = 13;
  end

  // Direct queue-to-queue exchange.
  bit [7:0] qa[$] = {0}, qb[$] = {0}, zq;
  bit enq;
  always_comb begin
    qa[0] = 2;
    if (enq) qa[0] = 11;
    zq = qb[0];
  end
  always_comb begin
    qb[0] = 4;
    if (enq && qa[0] != 0) qb[0] = 13;
  end

  // Associative array exchange with string and integer keys.
  logic [7:0] aa[string] = '{default: 8'd0}, ab[int] = '{default: 8'd0}, za;
  bit ena;
  always_comb begin
    aa["k"] = 8'd2;
    if (ena) aa["k"] = 8'd11;
    za = ab[3];
  end
  always_comb begin
    ab[3] = 8'd4;
    if (ena && aa["k"] != 0) ab[3] = 8'd13;
  end

  initial begin
    #1 e1.raw = 0; e2.raw = 0; e3.raw[65] = 0;
    #1 on1 = 1; on2 = 1; on3 = 1;
    #1 e1.raw = 1; e2.raw = 1; e3.raw[65] = 1; enq = 1; ena = 1;
    #1 $display("both=%0d %0d %0d %b %b", x1, y1, z1, sx1, sy1);
       $display("scalar=%0d %0d %0d %b %b", x2, y2, z2, sx2, sy2);
       $display("net=%0d %0d %0d queues=%0d %0d %0d assoc=%0d %0d %0d",
                x3, y3, z3, qa[0], qb[0], zq, aa["k"], ab[3], za);
    r1[0] = 1;
    #1 $display("r1=%0d %0d %0d", x1, y1, z1);
    e1.raw = 0; e2.raw = 0;
    #1 q1[0] = 1; q2[0] = 1;
    #1 $display("after=%0d %0d %0d %0d %0d %0d ticks=%0d",
                x1, y1, z1, x2, y2, z2, ticks);
    $finish(0);
  end

  // CHECK: both=11 13 13 1 1
  // CHECK-NEXT: scalar=1 1 1 1 1
  // CHECK-NEXT: net=11 13 13 queues=11 13 13 assoc=11 13 13
  // CHECK-NEXT: r1=11 4 4
  // CHECK-NEXT: after=11 4 4 1 0 0 ticks=1
endmodule
`endif
