// RUN: talos -O0 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=BATCHES < %t.log

// The clocks of four clocking blocks are registers that `<=` writes: a scalar,
// a variable of 256 bits, a member of an array, and one that a moving index
// selects. The runtime records their events itself. Forked processes with proven
// waits for the same registers leave the compiled batches on, and neither loses
// an event of the other (IEEE 1800-2023 9.4.2, 14.10, 14.13).
// BATCHES: aot_nba_batches=400

// CHECK-DAG: {{^}}75 cb 7{{$}}
// CHECK-DAG: {{^}}125 cs 12 1{{$}}
// CHECK-DAG: {{^}}165 cw 16{{$}}
// CHECK-DAG: {{^}}195 cb 19{{$}}
// CHECK-DAG: {{^}}265 cs 26{{$}}
// CHECK-DAG: {{^}}315 task b 32{{$}}
// CHECK-DAG: {{^}}325 task w 33{{$}}
// CHECK-DAG: {{^}}365 cw 36{{$}}
// CHECK-DAG: {{^}}375 cd 37{{$}}
// CHECK-DAG: {{^}}635 task b 64{{$}}
// CHECK-DAG: {{^}}645 task w 65{{$}}
// CHECK-DAG: {{^}}855 cd 85{{$}}
// CHECK-DAG: {{^}}955 task b 96{{$}}
// CHECK-DAG: {{^}}965 task w 97{{$}}
// CHECK-DAG: {{^}}1275 task b 128{{$}}
// CHECK-DAG: {{^}}1285 task w 129{{$}}
// CHECK-DAG: {{^}}1595 task b 160{{$}}
// CHECK-DAG: {{^}}1605 task w 161{{$}}
// CHECK-DAG: {{^}}1915 task b 192{{$}}
// CHECK-DAG: {{^}}1925 task w 193{{$}}
// CHECK-DAG: {{^}}2235 task b 224{{$}}
// CHECK-DAG: {{^}}2245 task w 225{{$}}
// CHECK-DAG: {{^}}2555 task b 0{{$}}
// CHECK-DAG: {{^}}2565 task w 257{{$}}
// CHECK-DAG: {{^}}2875 task b 32{{$}}
// CHECK-DAG: {{^}}2885 task w 289{{$}}
// CHECK-DAG: {{^}}3195 task b 64{{$}}
// CHECK-DAG: {{^}}3205 task w 321{{$}}
// CHECK-DAG: {{^}}3515 task b 96{{$}}
// CHECK-DAG: {{^}}3525 task w 353{{$}}
// CHECK-DAG: {{^}}3835 task b 128{{$}}
// CHECK-DAG: {{^}}3845 task w 385{{$}}
// CHECK-DAG: {{^}}4000 end 400 cccccccccccccccc 144 100{{$}}

module design_task_wait_trackers;
  bit clk; int n;
  logic s; logic [255:0] w; logic [7:0] b[4]; logic [7:0] d[4];
  logic [31:0] l[8];
  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) s <= ~s;
  always @(posedge clk) w <= {w[254:0], ~w[1]};
  always @(posedge clk) b[2] <= b[2] + 1;
  always @(posedge clk) d[n % 4] <= d[n % 4] + 1;
  for (genvar i = 0; i < 8; i++) begin : g
    initial l[i] = i + 1;
    always @(posedge clk) l[i] <= {l[i][30:0], l[i][31] ^ l[i][21] ^ l[i][1]};
  end
  initial begin s = 0; w = 0; foreach (b[i]) begin b[i] = 0; d[i] = 0; end end
  clocking cs @(posedge s); input n; endclocking
  clocking cw @(posedge w); input n; endclocking
  clocking cb @(b[2]); input n; endclocking
  clocking cd @(posedge d[1][1]); input n; endclocking
  always @(posedge clk) if (n == 5) fork
    #100000;
    forever begin @(b[2]); if (b[2] % 32 == 0) $display("%0t task b %0d", $time, b[2]); end
    forever begin @(posedge w[0]); if (n % 32 == 1) $display("%0t task w %0d", $time, n); end
  join_none
  initial begin repeat (7) @(cs); $display("%0t cs %0d %b", $time, cs.n, s); #100 repeat (3) @(cs); $display("%0t cs %0d", $time, cs.n); end
  initial begin repeat (5) @(cw); $display("%0t cw %0d", $time, cw.n); #100 repeat (3) @(cw); $display("%0t cw %0d", $time, cw.n); end
  initial begin repeat (9) @(cb); $display("%0t cb %0d", $time, cb.n); #100 repeat (3) @(cb); $display("%0t cb %0d", $time, cb.n); end
  initial begin repeat (3) @(cd); $display("%0t cd %0d", $time, cd.n); #100 repeat (3) @(cd); $display("%0t cd %0d", $time, cd.n); end
`ifdef ZERO
  default clocking cs;
  initial begin @(posedge s); ##0; $display("%0t z0", $time); ##3; $display("%0t z3", $time); #0 ##0; $display("%0t z00", $time); ##2; $display("%0t z2", $time); end
  always @(b[2]) if (b[2] == 40) begin ##0; $display("%0t zb", $time); end
`endif
`ifdef EXACT
  int e1, e2;
  always @(posedge s iff b[2][0]) e1++;
  always @(posedge clk iff $rose(w[0], @(posedge clk))) e2++;
  assert property (@(posedge s) ##1 1'b1);
  final $display("e %0d %0d", e1, e2);
`endif
  initial #4000 begin $display("%0t end %0d %h %0d %0d", $time, n, w[63:0], b[2], d[1]); $finish(0); end
endmodule
