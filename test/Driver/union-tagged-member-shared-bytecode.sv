// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A 2-state tagged union inside an untagged union with 4-state members keeps its
// tag, also over X and Z bits (IEEE 1800-2023 7.3.2).
module top;
  typedef union tagged { bit [7:0] A; bit [3:0] B; } tagged_t;
  typedef struct { tagged_t t; bit [7:0] k; } struct_t;
  typedef union {
    logic [63:0] w;
    tagged_t array [2];
    struct_t s;
    struct_t structs [2];
  } union_t;
  union_t u, v;
  initial begin
    u.w = 'z;
    u.s.t = tagged A 8'h5a;
    u.s.k = 3;
    // CHECK: 5a 03
    if (u.s.t matches tagged A .n) $display("%h %h", n, u.s.k);
    else $display("no match");
    v.w = 'x;
    v.s = u.s;
    // CHECK-NEXT: 5a 03
    if (v.s.t matches tagged A .n) $display("%h %h", n, v.s.k);
    else $display("no match");
    v.w = 'x;
    v.s <= u.s;
    #1;
    // CHECK-NEXT: 5a 03
    if (v.s.t matches tagged A .n) $display("%h %h", n, v.s.k);
    else $display("no match");
    v.w = 'x;
    v.structs[1] = u.s;
    // CHECK-NEXT: 5a 03
    if (v.structs[1].t matches tagged A .n)
      $display("%h %h", n, v.structs[1].k);
    else $display("no match");
    v.w = 'z;
    v.array[1] = tagged B 4'h9;
    // CHECK-NEXT: 9
    if (v.array[1] matches tagged B .n) $display("%h", n);
    else $display("no match");
  end
endmodule
