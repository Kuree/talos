// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A ref port is connected to a variable of an equivalent type and names that
// variable (IEEE 1800-2023 23.3.3.2). A packed structure and a vector with the
// same number of bits, states and sign are equivalent (6.22.2).
typedef struct packed {
  logic [3:0] high, low;
} halves;
typedef struct packed {
  logic [1:0] top;
  logic [5:0] rest;
} uneven;

module vectors (
    ref logic [7:0] value,
    ref logic [0:7] reversed,
    input logic go
);
  int changes;
  always @(posedge go) begin
    value[3:0] = value[7:4] + 1;
    reversed[0] = 1;
    #1 value = value + 8'h10;
  end
  always @(value) changes++;
endmodule

module inner (
    ref halves item,
    input logic go
);
  always @(posedge go) item.high = 4'h9;
endmodule

module outer (
    ref logic [7:0] item,
    input logic go
);
  inner child (item, go);
endmodule

module signs (
    ref bit signed [7:0] value,
    input logic go
);
  always @(posedge go) value = value >>> 1;
endmodule

module top;
  logic go = 0;
  halves first = 8'h52;
  uneven second = 0, third = 0;
  bit signed [3:-4] number = -100;
  logic [1:0][3:0] nested = 8'h21;
  struct {
    int number;
    halves member;
  } record;

  vectors a (first, second, go);
  vectors b (nested, record.member, go);
  outer c (third, go);
  signs d (number, go);

  initial begin
    record.member = 0;
    #1 go = 1;
    #2;
    // CHECK: first 66 low 6 second 10000000 top 10 changes 2
    $display("first %h low %h second %b top %b changes %0d", first, first.low,
             second, second.top, a.changes);
    // CHECK-NEXT: nested 33 member 80
    $display("nested %h member %h", nested, record.member);
    // CHECK-NEXT: third 90 top 10
    $display("third %h top %b", third, third.top);
    // CHECK-NEXT: number -50
    $display("number %0d", number);
    $finish(0);
  end
endmodule
