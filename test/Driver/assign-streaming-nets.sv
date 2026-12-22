// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A continuous assignment may unpack a stream into several nets (IEEE
// 1800-2023 10.3.2, 11.4.14.3, 11.4.14.4).
module top;
  logic [11:0] x;
  wire [3:0] low, last;
  wire [7:0] high, first;
  uwire [3:0] single;
  uwire [7:0] other;
  logic [3:0] c;
  logic [7:0] d;
  wire [15:0] part;
  assign {>>{high, low}} = x;
  assign {<<4{first, last}} = x;
  assign {>>{other, single}} = x;
  assign {>>{d, c}} = x;
  assign {>>{part[15:8], part[3:0]}} = x;
  // Only the elements in the range are driven.
  wire [3:0] some[0:3];
  assign {>>{some with [1:2]}} = x[11:4];
  assign some[3] = 9;
  // A second driver of one of the nets.
  assign low = 4'bz01z;
  initial begin
    x = 12'habc;
    #1;
    // CHECK: ab 1xx0
    $display("%h %b", high, low);
    // CHECK-NEXT: cb a ab c ab c
    $display("%h %h %h %h %h %h", first, last, other, single, d, c);
    // CHECK-NEXT: abzc
    $display("%h", part);
    // CHECK-NEXT: z a b 9
    $display("%h %h %h %h", some[0], some[1], some[2], some[3]);
    x = 12'h125;
    #1;
    // CHECK-NEXT: 12 0xx1
    $display("%h %b", high, low);
    // CHECK-NEXT: 52 1 12 5 12z5
    $display("%h %h %h %h %h", first, last, other, single, part);
    // CHECK-NEXT: z 1 2 9
    $display("%h %h %h %h", some[0], some[1], some[2], some[3]);
  end
endmodule
