// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A struct that holds an unpacked union and other fields can be read whole,
// as an always_comb does (IEEE 1800-2023 7.3, 9.2.2.2). The union keeps its
// unknown bits when a member has four-state leaves, and a tagged union keeps
// its tag (7.3.2).

module top;
  typedef logic [7:0] bytes_t [1:2];
  typedef logic [15:0] halves_t [1:0];
  typedef union { halves_t h; bytes_t b; } mixed_t;
  typedef struct { mixed_t u; logic [3:0] tag; } holder_t;
  typedef union { int i; byte c; } small_t;
  typedef struct { small_t u; int n; } pair_t;
  holder_t a, a_copy;
  pair_t p, p_copy;
  pair_t list[2], list_copy[2];
  typedef union tagged { int A; logic [7:0] B; } choice_t;
  typedef struct { choice_t u; int n; } tagged_t;
  tagged_t t, t_copy;
  always_comb t_copy = t;
  task automatic show(string name, tagged_t value);
    case (value.u) matches
      tagged A .x: $display("%s n=%0d A=%0d", name, value.n, x);
      tagged B .y: $display("%s n=%0d B=%h", name, value.n, y);
    endcase
  endtask
  always_comb a_copy = a;
  always_comb p_copy = p;
  always_comb list_copy = list;
  initial begin
    a.tag = 4'h3;
    a.u.h[0] = 16'h1234;
    p.n = 7;
    p.u.i = 42;
    list[1].u.i = 5;
    list[1].n = 9;
    t.n = 7;
    t.u = tagged B 8'h5a;
    #1 $display("a tag=%h h0=%h", a_copy.tag, a_copy.u.h[0]);
    $display("p n=%0d i=%0d", p_copy.n, p_copy.u.i);
    $display("list n=%0d i=%0d", list_copy[1].n, list_copy[1].u.i);
    show("t", t_copy);
    a.u.h[1] = 16'hx0f0;
    t.u = tagged A 33;
    #1 $display("a h1=%h", a_copy.u.h[1]);
    show("t", t_copy);
  end
endmodule

// CHECK: a tag=3 h0=1234
// CHECK: p n=7 i=42
// CHECK: list n=9 i=5
// CHECK: t n=7 B=5a
// CHECK: a h1=x0f0
// CHECK: t n=7 A=33
