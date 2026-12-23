// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A ref port of an interface may connect to an element or a member of a
// variable (IEEE 1800-2023 23.3.3.2). A virtual interface names that part of
// the variable for the instance it holds (25.9).

typedef struct {
  int other;
  logic [7:0] part;
} record;
interface port(ref logic [7:0] r);
endinterface
interface outer(ref logic [7:0] pair[2]);
  port inner(pair[1]);
endinterface
interface trigger(output event e);
endinterface

module top;
  logic [7:0] whole = 1, array[2] = '{2, 3}, table_[2][2];
  record records[2];
  event events[2];
  port p0(whole), p1(array[1]), p2(records[1].part);
  outer nested(table_[1]);
  trigger t0(events[0]), t1(events[1]);
  virtual port v, own;
  virtual trigger t;
  int sum, runs;
  always_comb begin
    own = p0;
    sum = own.r;
    own = p1;
    sum += 1000 * own.r;
    runs++;
  end
  task clear;
    runs = 0;
  endtask
  initial begin
    // CHECK: 01 03 00
    v = p0; $write("%h ", v.r);
    v = p1; $write("%h ", v.r);
    records[1].part = 0;
    v = p2; $display("%h", v.r);
    // CHECK-NEXT: 1 7 9 0
    v = p1; v.r = 7;
    v = p2; v.r = 9;
    #1 $display("%0d %0d %0d %0d", whole, array[1], records[1].part,
                records[1].other);
    // CHECK-NEXT: 05 06
    v = nested.inner; table_[1][1] = 5; $write("%h ", v.r);
    v.r = 6; $display("%h", table_[1][1]);
    // CHECK-NEXT: 7001
    $display("%0d", sum);
    // CHECK-NEXT: 7004
    whole = 4; #1 $display("%0d", sum);
    // CHECK-NEXT: 8004 1
    clear();
    array[1] = 8; #1 $display("%0d %0d", sum, runs);
    // CHECK-NEXT: 8004 0
    clear();
    array[0] = 9; #1 $display("%0d %0d", sum, runs);
    t = t1;
    fork
      begin @(t.e); $display("selected"); end
      begin @(events[0]); $display("other"); end
    join_none
    // CHECK-NEXT: selected
    #1 -> events[1];
    // CHECK-NEXT: other
    #1 t = t0; -> t.e;
    #1 $finish(0);
  end
endmodule
