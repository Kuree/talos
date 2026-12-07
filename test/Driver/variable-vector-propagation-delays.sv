// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

`timescale 1ns/1ns

module fixed_bit(p);
  input p;
  wor #1 p;
endmodule

module vector_view(input wire [1:0] inputs, output wire [1:0] observed);
  assign observed = inputs;
endmodule

module top;
  int rise = 4, fall = 2;
  logic [3:0] vector_data = 4'b0001;
  wire [3:0] continuous_vector;
  wire [3:0] #(rise, fall) delayed_vector;
  assign #(rise, fall) continuous_vector = vector_data;
  assign delayed_vector = vector_data;

  // IEEE 1800-2023 23.3.3.7 (lrm-2023.txt:49285–49296,49324–49338).
  // The internal wor dominates bit zero. The other bits keep the variable
  // delay from the declaration of delayed_vector.
  fixed_bit fixed_driver(delayed_vector[0]);

  logic source = 0;
  bit enabled = 1;
  wire min_gate;
  bufif1 #(rise, fall) gate(min_gate, source, enabled);

  // IEEE 1800-2023 28.16 (lrm-2023.txt:56479–56491). Here the smaller
  // delay is the rise value. X and Z both take one tick.
  int fast_rise = 1, slow_fall = 5;
  wire min_rise_gate;
  bufif1 #(fast_rise, slow_fall) faster_rise(min_rise_gate, source, enabled);

  // IEEE 1800-2023 28.16 (lrm-2023.txt:56470–56491). Read delay from
  // the dominating net and choose it after resolving both contributions.
  logic left = 0, right = 1'bz;
  bit fixed_data = 0;
  wire #(rise, fall) shared_bus;
  wire #1 fixed_net;
  wire [1:0] mixed_view;
  assign shared_bus = left;
  assign shared_bus = right;
  assign fixed_net = fixed_data;
  vector_view mirrored({shared_bus, fixed_net}, mixed_view);

  // Talos uses zero for negative distributed delays, a case IEEE 1800-2023
  // leaves unspecified. Clause 9.4.1 defines two's-complement unsigned
  // conversion for procedural delays (lrm-2023.txt:14733–14735).
  int negative_integer = -1;
  realtime negative_real = -0.5;
  bit immediate_data = 0;
  wire immediate_integer, immediate_real;
  assign #(negative_integer) immediate_integer = immediate_data;
  assign #(negative_real) immediate_real = immediate_data;

  time last_continuous, last_net, last_gate, last_bus, last_view;
  time last_integer, last_real;
  time last_fast_x, last_fast_z;
  always @(min_rise_gate)
    if (min_rise_gate === 1'bx)
      last_fast_x = $time;
    else if (min_rise_gate === 1'bz)
      last_fast_z = $time;
  always @(continuous_vector) last_continuous = $time;
  always @(delayed_vector) last_net = $time;
  always @(min_gate) last_gate = $time;
  always @(shared_bus) last_bus = $time;
  always @(mixed_view) last_view = $time;
  always @(immediate_integer) last_integer = $time;
  always @(immediate_real) last_real = $time;

  task sample;
    $display("t=%0d vector=%b/%b@%0d/%0d gate=%b@%0d bus=%b/%b@%0d/%0d",
             $time, continuous_vector, delayed_vector,
             last_continuous, last_net, min_gate, last_gate,
             shared_bus, mixed_view, last_bus, last_view);
  endtask

  initial begin
    #5 sample();
    #1 vector_data = 4'b0010;
    source = 1'bx;
    right = 1;
    fixed_data = 1;
    immediate_data = 1;
    #1 fall = 1;
    #2 sample();
    #2 sample();
    rise = 3;
    left = 1'bz;
    enabled = 0;
    #2 sample();
    #2 sample();
    $display("negative=%b%b@%0d/%0d", immediate_integer, immediate_real,
             last_integer, last_real);
    $display("rise-min x=%0d z=%0d", last_fast_x, last_fast_z);
    $finish;
  end
endmodule

// CHECK: t=5 vector=0001/0001@4/2 gate=0@2 bus=0/00@2/2
// CHECK-NEXT: t=9 vector=0001/0000@4/7 gate=x@8 bus=x/x1@8/8
// CHECK-NEXT: t=11 vector=0010/0010@10/10 gate=x@8 bus=x/x1@8/8
// CHECK-NEXT: t=13 vector=0010/0010@10/10 gate=z@12 bus=x/x1@8/8
// CHECK-NEXT: t=15 vector=0010/0010@10/10 gate=z@12 bus=1/11@14/14
// CHECK-NEXT: negative=11@6/6
// CHECK-NEXT: rise-min x=7 z=12
