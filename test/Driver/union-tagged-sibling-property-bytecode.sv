// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A write to one member of a struct in an untagged union of a class property
// keeps the tag of a tagged union next to it (IEEE 1800-2023 7.3.2).
module top;
  typedef union tagged { logic [7:0] A; logic [15:0] B; } tagged_t;
  typedef union {
    logic [63:0] w;
    struct { tagged_t t; logic [7:0] x; } s;
    struct { tagged_t t; bit [7:0] x; } two_state;
  } union_t;
  class C;
    union_t u;
  endclass
  C c = new;
  initial begin
    c.u.s.t = tagged A 8'h5a;
    c.u.s.x = 8'h33;
    c.u.s.x[1:0] = 0;
    // CHECK: match 5a 30
    if (c.u.s.t matches tagged A .n) $display("match %h %h", n, c.u.s.x);
    else $display("no match");
    c.u.s.x[7:6] <= 3;
    #1;
    // CHECK-NEXT: match 5a f0
    if (c.u.s.t matches tagged A .n) $display("match %h %h", n, c.u.s.x);
    else $display("no match");
    c.u.two_state.t = tagged A 8'h5a;
    c.u.two_state.x = 8'h12;
    // CHECK-NEXT: match 5a 12
    if (c.u.two_state.t matches tagged A .n)
      $display("match %h %h", n, c.u.two_state.x);
    else $display("no match");
  end
endmodule
