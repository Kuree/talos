// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: always_comb is sensitive to the longest
// static prefix of what it reads. A change of another member of a net, or of
// another element of a net array, does not run a process that reads a
// constant select of one; a change of the part it reads does, also when the
// whole net is forced.

module top;
  typedef struct packed {
    logic a, b;
  } pair_t;
  typedef struct {
    logic [3:0] arr[2];
    pair_t q;
  } record_t;
  wire pair_t n;
  wire record_t r;
  logic da = 0, db = 0;
  logic [3:0] d = 0;
  assign n.a = da;
  assign n.b = db;
  assign r.arr[0] = 0;
  assign r.arr[1] = d;
  assign r.q = {1'b0, d[0]};
  int member = 0, nested = 0, field = 0;
  function void count_member(logic value); member++; endfunction
  function void count_nested(logic value); nested++; endfunction
  function void count_field(logic value); field++; endfunction
  always_comb count_member(n.a);
  always_comb count_nested(r.arr[0][1]);
  always_comb count_field(r.q.a);
  initial begin
    int m, s, f;
    #1 m = member;
    s = nested;
    f = field;
    db = 1;
    d = 4'b0101;
    #1 $display("others: member=%0d nested=%0d field=%0d", member - m,
                nested - s, field - f);
    da = 1;
    #1 $display("read part: member=%0d", member - m);
    force n = 2'b01;
    #1 $display("forced: member=%0d", member - m);
    release n;
    #1 $display("released: member=%0d", member - m);
    #1 $finish;
  end
endmodule

// CHECK: others: member=0 nested=0 field=0
// CHECK-NEXT: read part: member=1
// CHECK-NEXT: forced: member=2
// CHECK-NEXT: released: member=3
