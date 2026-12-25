// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A nonblocking update of time zero takes place after the #0 of the process
// that made it and stores the values of that process, also where generated
// code runs in between and writes the same variables at other times (IEEE
// 1800-2023 4.4.2.3, 4.4.2.4, 4.5, 10.4.2).
module native_startup_nba_fork;
  logic clk = 0;
  logic a = 0, go = 0;
  logic b = 0;
  logic [7:0] whole = 8'h11, part = 8'h22;
  logic [3:0] unknown = 0;
  int hits = 0, changes = 0, ticks = 0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    ticks++;
    if (go) begin
      b <= 0;
      whole <= 8'h33;
      part[6:3] <= 4'h0;
      unknown <= 1;
    end
  end
  always @(a or b) if (a && b) hits++;
  always @(whole) changes++;
  initial begin
    fork #1000; join_none
    a = 1;
    b <= 1;
    whole <= 8'ha5;
    part[6:3] <= 4'hc;
    unknown <= 4'b1x0z;
    #0 $display("zero b=%b whole=%h part=%h unknown=%b", b, whole, part,
                unknown);
    // CHECK: zero b=0 whole=11 part=22 unknown=0000
    // TWO: zero b=0 whole=11 part=22 unknown=0000
    #1 $display("one b=%b whole=%h part=%h unknown=%b", b, whole, part,
                unknown);
    // CHECK: one b=1 whole=a5 part=62 unknown=1x0z
    // TWO: one b=1 whole=a5 part=62 unknown=1000
    $display("hits=%0d changes=%0d", hits, changes);
    // CHECK: hits=1 changes=1
    // TWO: hits=1 changes=1
    go = 1;
    #10 go = 0;
    $display("end b=%b whole=%h part=%h unknown=%b", b, whole, part, unknown);
    // CHECK: end b=0 whole=33 part=02 unknown=0001
    // TWO: end b=0 whole=33 part=02 unknown=0001
    #10 $display("changes=%0d ticks=%0d", changes, ticks);
    // CHECK: changes=2 ticks=2
    // TWO: changes=2 ticks=2
    $finish;
  end
endmodule
