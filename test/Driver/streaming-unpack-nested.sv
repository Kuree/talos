// A streaming concatenation in a streaming assignment target unpacks its part
// of the stream (IEEE 1800-2023 11.4.14, 11.4.14.3).

// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

module top;
  logic [7:0] a, b, first, second;
  logic [3:0] c;
  bit [7:0] list[2];
  byte bytes[$];
  logic [15:0] source = 16'h1234;
  wire [7:0] left, right;
  assign {<<{left, {<<{right}}}} = source;
  initial begin
    {<<{a, {<<{b}}}} = source;
    // CHECK: 2c 12
    $display("%h %h", a, b);
    {>>{a, {<<4{{>>{b}}}}}} = source;
    // CHECK-NEXT: 12 43
    $display("%h %h", a, b);
    // The two-state elements have no z.
    {>>{{<<8{list}}, {<<{a[3:0], b[7:4]}}}} = 24'h12345z;
    // CHECK-NEXT: 34 12 zzzz 1010
    $display("%h %h %b %b", list[0], list[1], a[3:0], b[7:4]);
    {<<8{bytes, {<<4{a}}}} = 24'h123456;
    // CHECK-NEXT: 21 56 34
    $display("%h %h %h", a, bytes[0], bytes[1]);
    {>>{first, {<<4{second}}}} <= #1 source;
    source = 16'h8001;
    // CHECK-NEXT: 80 80
    #1 $display("%h %h", left, right);
    // CHECK-NEXT: 12 43
    #1 $display("%h %h", first, second);
    // A source with more bits gives its leftmost ones.
    {>>{c, {<<2{a}}}} = 16'habcd;
    // CHECK-NEXT: a 3e
    $display("%h %h", c, a);
  end
endmodule
