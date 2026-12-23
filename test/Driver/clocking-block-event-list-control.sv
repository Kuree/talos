// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A process that waits for a clocking block in an event list and is suspended,
// killed or disabled between the clocking event and the block event does not
// resume at that block event (IEEE 1800-2023 9.4.2.1, 9.7, 14.10). The list may
// name a block of a virtual interface and several blocks.
interface bi(input bit c); logic [3:0] d; clocking cb @(posedge c); input d; endclocking endinterface
module top;
  bit c, e; int q; bi b(c); virtual bi v;
  clocking cb @(posedge c); endclocking
  string s1, s2, s3, s4, s5, s6;
  process p, k, z;
  always @(posedge c) q <= q + 1;
  initial begin v = b; forever begin @(v.cb or posedge e); s1 = {s1, $sformatf(" %0t:%0d/%0d", $time, v.cb.d, q)}; end end
  initial begin v = b; forever begin @(v.cb); s2 = {s2, $sformatf(" %0t:%0d/%0d", $time, v.cb.d, q)}; end end
  // Suspended between the clocking edge and its block event
  initial begin p = process::self(); forever begin @(cb or posedge e); s3 = {s3, $sformatf(" %0t:%0d", $time, q)}; end end
  initial begin @(posedge c); p.suspend(); #3 p.resume(); end
  // Killed there
  initial begin k = process::self(); forever begin @(cb, posedge e); s4 = {s4, $sformatf(" %0t:%0d", $time, q)}; end end
  initial begin repeat (2) @(posedge c); k.kill(); end
  // Disabled there
  initial begin : blk fork forever begin @(cb, posedge e); s5 = {s5, $sformatf(" %0t:%0d", $time, q)}; end join_none
    repeat (2) @(posedge c); disable fork; end
  // Several blocks and a named event
  event n;
  clocking c2 @(negedge c); endclocking
  initial forever begin @(cb or c2 or n); s6 = {s6, $sformatf(" %0t:%0d", $time, q)}; end
  initial begin
    b.d = 7;
    #5 c = 1; b.d = 8; #5 c = 0; #1 e = 1; #1 -> n; #3 c = 1; #5 c = 0; #5 c = 1;
    #1 $display("1%s\n2%s\n3%s\n4%s\n5%s\n6%s", s1, s2, s3, s4, s5, s6); $finish;
  end
endmodule

// CHECK: 1 5:7/1 11:7/1 15:8/2 25:8/3
// CHECK-NEXT: 2 5:7/1 15:8/2 25:8/3
// CHECK-NEXT: 3 11:1 15:2 25:3
// CHECK-NEXT: 4 5:1 11:1
// CHECK-NEXT: 5 5:1 11:1
// CHECK-NEXT: 6 5:1 10:1 12:1 15:2 20:2 25:3
