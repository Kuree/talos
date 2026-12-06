// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s

// IEEE 1800-2023 9.4.5 and 10.4 (LRM lines 15107–15124,
// 16100–16105, 16149–16154) capture the RHS and repeat count before
// waiting. A blocking assignment resolves its target at resumption.
module top;
  logic [7:0] data[0:3] = '{8'ha0, 8'ha1, 8'ha2, 8'ha3};
  logic [7:0] packet[$] = '{8'hf0};
  logic [15:0] source = 16'h1122;
  int first = 0, count = 1, repeats = 2;
  event trigger;

  initial begin
    fork
      begin
        {>>{data with [first +: count]}} = #2 source;
        $display("blocking-range=%h%h%h%h", data[0], data[1], data[2], data[3]);
      end
      begin
        #1;
        first = 1;
        count = 2;
        source = 16'hffff;
      end
    join

    source = 16'h3344;
    fork
      begin
        {>>{packet}} = @(trigger) source;
        $display("blocking-event=%0d:%h%h", packet.size(), packet[0], packet[1]);
      end
      begin
        #1;
        source = 16'hdead;
        $display("event-pending=%0d:%h", packet.size(), packet[0]);
        -> trigger;
      end
    join

    source = 16'h5566;
    fork
      begin
        {>>{packet}} = repeat (repeats) @(trigger) source;
        $display("blocking-repeat=%0d:%h%h", packet.size(), packet[0], packet[1]);
      end
      begin
        #1;
        source = 16'hdead;
        repeats = 1;
        -> trigger;
        #1;
        $display("repeat-pending=%0d:%h%h", packet.size(), packet[0], packet[1]);
        -> trigger;
      end
    join

    first = 1;
    count = 2;
    source = 16'h7788;
    {>>{data with [first +: count]}} <= #2 source;
    first = 0;
    count = 1;
    source = 16'hdead;
    data[3] = 8'h99;
    #1;
    $display("nba-pending=%h%h%h%h", data[0], data[1], data[2], data[3]);
    #2;
    $display("nba-applied=%h%h%h%h", data[0], data[1], data[2], data[3]);
    source = 16'hbbcc;
    repeats = 2;
    {>>{packet}} <= repeat (repeats) @(trigger) source;
    repeats = 1;
    source = 16'hdead;
    #1;
    -> trigger;
    #1;
    $display("queue-nba-pending=%0d:%h%h", packet.size(), packet[0], packet[1]);
    -> trigger;
    #1;
    $display("queue-nba-applied=%0d:%h%h", packet.size(), packet[0], packet[1]);

    source = 16'hddee;
    fork
      begin
        {>>{packet}} = #2 source;
        $display("queue-blocking-delay=%0d:%h%h", packet.size(), packet[0],
                 packet[1]);
      end
      begin
        #1;
        source = 16'hdead;
      end
    join
    $finish;
  end
endmodule

// CHECK: blocking-range=a01122a3
// CHECK-NEXT: event-pending=1:f0
// CHECK-NEXT: blocking-event=2:3344
// CHECK-NEXT: repeat-pending=2:3344
// CHECK-NEXT: blocking-repeat=2:5566
// CHECK-NEXT: nba-pending=a0112299
// CHECK-NEXT: nba-applied=a0778899
// CHECK-NEXT: queue-nba-pending=2:5566
// CHECK-NEXT: queue-nba-applied=2:bbcc
// CHECK-NEXT: queue-blocking-delay=2:ddee
