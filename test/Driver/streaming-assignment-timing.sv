// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s

// IEEE 1800-2023 9.4.5 and 10.4 (LRM lines 15107–15124,
// 16100–16105, 16149–16154) capture the RHS at encounter. A blocking
// assignment resolves the destination when it resumes. An NBA captures
// its destination at encounter and publishes in the NBA region.
module top;
  logic [7:0] a = 8'h11, b = 8'h22;
  logic [15:0] source = 16'h3456;
  logic [7:0] packet[$] = '{8'h78, 8'h9a};
  logic [7:0] data[0:3] = '{8'ha0, 8'ha1, 8'ha2, 8'ha3};
  int first = 1, width = 2;
  event trigger;

  initial begin
    {>>{a,b}} <= source;
    $display("before=%h%h", a, b);
    #1;
    $display("after=%h%h", a, b);

    fork
      begin
        {>>{a,b}} = #2 packet;
        $display("blocking=%h%h", a, b);
      end
      begin
        #1;
        packet[0] = 8'hde;
        packet[1] = 8'had;
      end
    join

    source = 16'habcd;
    {>>{a,b}} <= #2 source;
    source = 16'h0000;
    #1;
    $display("delay-pending=%h%h", a, b);
    #2;
    $display("delay-applied=%h%h", a, b);

    source = 16'h8735;
    {<<4{a,b}} <= @(trigger) source;
    source = 16'h0000;
    #1;
    -> trigger;
    #1;
    $display("event=%h%h", a, b);

    {>>{data with [1:2]}} <= 16'h1122;
    data[0] = 8'hee;
    data[3] = 8'hff;
    #1;
    $display("range=%h%h%h%h", data[0], data[1], data[2], data[3]);

    source = 16'h3344;
    {>>{data with [first +: width]}} <= @(trigger) source;
    first = 0;
    width = 1;
    source = 16'h0000;
    data[3] = 8'h99;
    #1;
    -> trigger;
    #1;
    $display("range-event=%h%h%h%h", data[0], data[1], data[2], data[3]);
    $finish;
  end
endmodule

// CHECK: before=1122
// CHECK-NEXT: after=3456
// CHECK-NEXT: blocking=789a
// CHECK-NEXT: delay-pending=789a
// CHECK-NEXT: delay-applied=abcd
// CHECK-NEXT: event=5378
// CHECK-NEXT: range=ee1122ff
// CHECK-NEXT: range-event=ee334499
