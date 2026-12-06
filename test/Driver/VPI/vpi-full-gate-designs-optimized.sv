// RUN: talos --vpi=full --execution-tier=native %s -o %t.native
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.native > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): under --vpi=full a gate without
// delays may get some, so its drives name its output drivers. The optimizing
// pipeline merges the three slice assignments to `w` (10.3.2,
// lrm-2023.txt:15873) into one driver; the gates' drivers then move into the
// freed IDs. The design compiles and simulates as it does without VPI: the
// gates are a not, a two-output buf (28.5, lrm-2023.txt:55198), a bufif1
// (28.6, lrm-2023.txt:55253), an and (28.4, lrm-2023.txt:55129) and a not
// array (28.3.5, lrm-2023.txt:54922), all with zero delays (28.16,
// lrm-2023.txt:56479). The bytecode twin is
// vpi-full-gate-designs-optimized-bytecode.test.
`timescale 1ns / 1ns
module top;
  reg [3:0] a = 1, b = 2, c = 3;
  reg x = 0, e = 0;
  wire [11:0] w;
  wire y, o1, o2, t, n;
  wire [1:0] v;
  assign w[3:0] = a;
  assign w[7:4] = b;
  assign w[11:8] = c;
  not g(y, x);
  buf bb(o1, o2, y);
  bufif1 bf(t, x, e);
  and an(n, x, y, e);
  not ga[1:0](v, {x, e});
  initial begin
    #1 $display("%0t %h %b %b %b %b %b %b", $time, w, y, o1, o2, t, n, v);
    x = 1;
    #1 $display("%0t %h %b %b %b %b %b %b", $time, w, y, o1, o2, t, n, v);
    e = 1; a = 9; c = 4'hc;
    #1 $display("%0t %h %b %b %b %b %b %b", $time, w, y, o1, o2, t, n, v);
    x = 0;
    #1 $display("%0t %h %b %b %b %b %b %b", $time, w, y, o1, o2, t, n, v);
    $finish;
  end
endmodule

// CHECK: 1 321 1 1 1 z 0 11
// CHECK-NEXT: 2 321 0 0 0 z 0 01
// CHECK-NEXT: 3 c29 0 0 0 1 0 00
// CHECK-NEXT: 4 c29 1 1 1 0 0 10

// The gates' eight output drivers (the bufif1's two polarity banks) are
// sites. VPI gives none of them delays, so every process keeps its native
// code: no stores go through a site, and none of the gates' drives runs on
// bytecode (DIAG), while the twin's run them all there.
// DIAG: talos-vpi-gate-delays sites=8 written=0 route=none moved_functions=0 moved_processes=0 site_stores=0 deoptimized=0 unwritten_bytecode_stores=0{{$}}
