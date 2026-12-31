// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o start && ./start 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE design.sv -o late && ./late 2>&1 | FileCheck %s
// RUN: cd %t && talos -O0 -DLATE design.sv -o generic && ./generic 2>&1 | FileCheck %s
// RUN: cd %t && talos -DLATE --execution-tier=bytecode design.sv -o bytecode && ./bytecode 2>&1 | FileCheck %s

// A file has the same effect at the start of the simulation and later (IEEE
// 1800-2023 32.9). Each input rises at 20 and falls at 40.

// The names of records: generate blocks, arrays of instances, names outside of
// the module and selects (32.4.1, 32.4.4). a[4:4] is not a[4].
// CHECK-NOT: error
// CHECK: generate 25.000 45.000
// CHECK-NEXT: array 1 1
// CHECK-NEXT: array 23.000 43.000
// CHECK-NEXT: outside 26.000 46.000
// CHECK-NEXT: element 23.000 43.000
// CHECK-NEXT: range 29.000 49.000
// CHECK-NEXT: part 24.000 44.000
// CHECK-NEXT: vector 27.000 48.000

// The precision is that of the load (3.14.1).
// CHECK-NEXT: precision 21.600 41.600

// Conditions compare by the value of their numbers.
// CHECK-NEXT: long 23.000 43.000
// CHECK-NEXT: question 23.000 43.000
// CHECK-NEXT: spaces 23.000 43.000

// LABEL (32.4.3): operators that skip an operand (11.3.5), wide integers, parts
// of them, reals and strings. The file rounds 2.5 to 3 ns and 0.5 to 1 ns
// (3.14.1).
// CHECK-NEXT: conditional 27.000 47.000
// CHECK-NEXT: logical 23.000 43.000
// CHECK-NEXT: wideother 26.000 43.000
// CHECK-NEXT: wide128 24.000 44.000
// CHECK-NEXT: wide200 25.000 45.000
// CHECK-NEXT: exact 26.000 46.000
// CHECK-NEXT: real 28.000 42.000
// CHECK-NEXT: text 23.000 49.000
// CHECK-NEXT: chain 28.000 46.000

// PATHPULSE for all paths of a cell (32.5).
// CHECK-NEXT: pulse x at 28

// The delayed load still sees the weak 0. Its sibling sees the new weak 1
// immediately (32.4.4).
// CHECK-NEXT: strength We1 We0 We1

//--- design.sv
`timescale 1ns/1ps
module probe(input wire y);
  realtime rise, fall;
  always @(y) if ($realtime >= 20) if (y) rise = $realtime; else fall = $realtime;
  task show(string name); $display("%s %.3f %.3f", name, rise, fall); endtask
endmodule

`timescale 1ns/1ns
module load(input wire i, output wire o); assign o = i; endmodule
module renamed(.ext(i), .o(o)); input wire i; output wire o; assign o = i; endmodule
module element(input wire [4:4] a, output wire [4:4] y);
  assign y = a;
  specify (a[4] => y[4]) = 9; endspecify
endmodule
module range(input wire [4:4] a, output wire [4:4] y);
  assign y = a;
  specify (a[4:4] => y[4:4]) = 9; endspecify
endmodule
module part(input wire [7:0] a, output wire [7:0] y);
  assign y = a;
  specify
    (a[7:4] => y[7:4]) = 9;
    (a[3:0] => y[3:0]) = 9;
  endspecify
endmodule
module vector(input wire [129:0] a, output wire [129:0] y);
  assign y = a;
  specify (a => y) = 9; endspecify
endmodule

module long(input wire a, g, output wire y);
  assign y = a;
  specify if (g == 128'd1) (a => y) = 9; endspecify
endmodule
module question(input wire a, g, output wire y);
  assign y = a;
  specify if (g == 1'b?) (a => y) = 9; endspecify
endmodule
module spaces(input wire a, g, output wire y);
  assign y = a;
  specify if (g == 2 'sb01) (a => y) = 9; endspecify
endmodule

module conditional(input wire a, output wire y);
  specparam cap = 2;
  assign y = a;
  specify (a => y) = (cap == 0 ? 7 : 12 / cap); endspecify
endmodule
module logical(input wire a, output wire y);
  specparam cap = 2;
  assign y = a;
  specify (a => y) = 3 + (cap != 0 && 12 / cap > 1); endspecify
endmodule
module wideother(input wire a, output wire y);
  specparam cap = 2;
  assign y = a;
  specify (a => y) = (cap, 128'd3); endspecify
endmodule
module wide128(input wire a, output wire y);
  specparam cap = 128'd2;
  assign y = a;
  specify (a => y) = cap; endspecify
endmodule
module wide200(input wire a, output wire y);
  specparam [199:0] cap = 200'd1 << 190;
  assign y = a;
  specify (a => y) = 5 + (cap >> 190); endspecify
endmodule
module exact(input wire a, output wire y);
  specparam cap = 64'd9007199254740992;
  assign y = a;
  specify (a => y) = 5 + (cap & 1); endspecify
endmodule
module real_(input wire a, output wire y);
  specparam cap = 1.5;
  assign y = a;
  specify (a => y) = (cap * 2, cap); endspecify
endmodule
module text(input wire a, output wire y);
  specparam mode = "ab", cap = 9;
  assign y = a;
  specify (a => y) = (mode == "ab" ? cap : 1, 9); endspecify
endmodule
module chain(input wire a, output wire y);
  specparam base = 1, twice = base * 2, sum = twice + base;
  assign y = a;
  specify (a => y) = (sum + 2, twice + 2); endspecify
endmodule
module pulse(input wire a, output wire y);
  specparam cap = 8;
  assign y = a;
  specify (a => y) = cap; endspecify
endmodule

module top;
  logic a = 0, p = 0;
  wire net_a = a;
  wire [129:0] wide = {130{a}};

  wire y_gen;
  if (1) begin : g load l(net_a, y_gen); end
  wire [1:0] y_array;
  load many[1:0](net_a, y_array);
  wire y_outside; renamed outside(net_a, y_outside);
  wire [4:4] y_element; element u_element(net_a, y_element);
  wire [4:4] y_range; range u_range(net_a, y_range);
  wire [7:0] y_part; part u_part(wide[7:0], y_part);
  wire [129:0] y_vector; vector u_vector(wide, y_vector);
  probe precision(net_a);
  wire y_long; long u_long(a, 1'b1, y_long);
  wire y_question; question u_question(a, 1'b1, y_question);
  wire y_spaces; spaces u_spaces(a, 1'b1, y_spaces);
  wire y_conditional; conditional u_conditional(a, y_conditional);
  wire y_logical; logical u_logical(a, y_logical);
  wire y_wideother; wideother u_wideother(a, y_wideother);
  wire y_wide128; wide128 u_wide128(a, y_wide128);
  wire y_wide200; wide200 u_wide200(a, y_wide200);
  wire y_exact; exact u_exact(a, y_exact);
  wire y_real; real_ u_real(a, y_real);
  wire y_text; text u_text(a, y_text);
  wire y_chain; chain u_chain(a, y_chain);
  wire y_pulse; pulse u_pulse(p, y_pulse);

  probe p_gen(y_gen), p_array0(y_array[0]), p_array1(y_array[1]),
      p_outside(y_outside), p_element(y_element), p_range(y_range),
      p_part(y_part[5]), p_vector(y_vector[129]), p_long(y_long),
      p_question(y_question), p_spaces(y_spaces),
      p_conditional(y_conditional), p_logical(y_logical),
      p_wideother(y_wideother), p_wide128(y_wide128), p_wide200(y_wide200),
      p_exact(y_exact), p_real(y_real), p_text(y_text), p_chain(y_chain);

  string strength;
  realtime x_at;
  always @(y_pulse) if (y_pulse === 1'bx && $realtime >= 20) x_at = $realtime;

  wire light;
  assign (weak1, weak0) light = a;
  wire unused0, unused1;
  load target(light, unused0), untouched(light, unused1);

  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("delays.sdf");
  end
  initial begin
    #20 a = 1; p = 1;
    #1 strength = $sformatf("%v %v %v", light, target.i, untouched.i);
    #3 p = 0;
    #16 a = 0;
    #20;
    p_gen.show("generate");
    // The record names many[1] only.
    $display("array %0d %0d", p_array0.rise == 20, p_array0.fall == 40);
    p_array1.show("array");
    p_outside.show("outside");
    p_element.show("element");
    p_range.show("range");
    p_part.show("part");
    p_vector.show("vector");
    precision.show("precision");
    p_long.show("long");
    p_question.show("question");
    p_spaces.show("spaces");
    p_conditional.show("conditional");
    p_logical.show("logical");
    p_wideother.show("wideother");
    p_wide128.show("wide128");
    p_wide200.show("wide200");
    p_exact.show("exact");
    p_real.show("real");
    p_text.show("text");
    p_chain.show("chain");
    $display("pulse x at %0d", x_at);
    $display("strength %s", strength);
  end
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE
      (PORT g/l/i (5)) (PORT many[1]/i (3)) (PORT outside/ext (6))
      (PORT precision/y (1.6)) (PORT target/i (5)))))
  (CELL (CELLTYPE "element") (INSTANCE u_element)
    (DELAY (ABSOLUTE (IOPATH a[4] y[4] (3)))))
  (CELL (CELLTYPE "range") (INSTANCE u_range)
    (DELAY (ABSOLUTE (IOPATH a[4] y[4] (3)))))
  (CELL (CELLTYPE "part") (INSTANCE u_part)
    (DELAY (ABSOLUTE (IOPATH a[7:4] y[7:4] (4)))))
  (CELL (CELLTYPE "vector") (INSTANCE u_vector)
    (DELAY (ABSOLUTE (IOPATH a y (7) (6))) (INCREMENT (IOPATH a y () (2)))))
  (CELL (CELLTYPE "long") (INSTANCE u_long)
    (DELAY (ABSOLUTE (COND g==1 (IOPATH a y (3))))))
  (CELL (CELLTYPE "question") (INSTANCE u_question)
    (DELAY (ABSOLUTE (COND g==1'bz (IOPATH a y (3))))))
  (CELL (CELLTYPE "spaces") (INSTANCE u_spaces)
    (DELAY (ABSOLUTE (COND g==1 (IOPATH a y (3))))))
  (CELL (CELLTYPE "conditional") (INSTANCE u_conditional)
    (LABEL (ABSOLUTE (cap 0))))
  (CELL (CELLTYPE "logical") (INSTANCE u_logical) (LABEL (ABSOLUTE (cap 0))))
  (CELL (CELLTYPE "wideother") (INSTANCE u_wideother)
    (LABEL (ABSOLUTE (cap 6))))
  (CELL (CELLTYPE "wide128") (INSTANCE u_wide128) (LABEL (ABSOLUTE (cap 4))))
  (CELL (CELLTYPE "wide200") (INSTANCE u_wide200)
    (LABEL (ABSOLUTE (cap 4))))
  (CELL (CELLTYPE "exact") (INSTANCE u_exact) (LABEL (INCREMENT (cap 1))))
  (CELL (CELLTYPE "real_") (INSTANCE u_real)
    (LABEL (ABSOLUTE (cap 2.5)) (INCREMENT (cap 0.5)))
    (DELAY (ABSOLUTE (IOPATH a y () (2)))))
  (CELL (CELLTYPE "text") (INSTANCE u_text) (LABEL (ABSOLUTE (cap 3))))
  (CELL (CELLTYPE "chain") (INSTANCE u_chain) (LABEL (ABSOLUTE (base 2))))
  (CELL (CELLTYPE "pulse") (INSTANCE u_pulse) (DELAY (PATHPULSE (1) (5)))))
