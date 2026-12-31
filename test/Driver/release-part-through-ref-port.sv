// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A release starts only the assignments of the part that it releases, also
// when it names an element or a field through a ref port (IEEE 1800-2023
// 10.6.2). A function shows it: nothing waits for the variable k that it reads.
module sub(ref int r, ref int s);
  task force_first; force r = 5; endtask
  task release_first; release r; endtask
  task force_both; force {r, s} = {32'd5, 32'd6}; endtask
  task release_both; release {r, s}; endtask
endmodule

module top;
  int x = 1, k = 10;
  int a[4];
  struct {int p; int q[2];} s;
  struct {int driven; int free;} t;
  function automatic int f(int y); return y + k; endfunction

  assign a[1] = f(x);
  assign a[2] = f(x + 1);
  assign s.p = f(x);
  assign s.q[1] = f(x + 1);
  assign t.driven = f(x);
  sub elements(a[1], a[2]);
  sub fields(s.p, s.q[1]);
  // Only the second one has an assignment.
  sub mixed(t.free, t.driven);

  task show(string name);
    $display("%s: %0d %0d, %0d %0d, %0d %0d", name, a[1], a[2], s.p, s.q[1],
             t.free, t.driven);
  endtask

  initial begin
    t.free = 3;
    #1 show("start");
    elements.force_first; fields.force_first; mixed.force_first;
    k = 20;
    #1 show("force one");
    elements.release_first; fields.release_first; mixed.release_first;
    #1 show("release one");
    elements.force_both; fields.force_both; mixed.force_both;
    k = 30;
    #1 show("force both");
    elements.release_both; fields.release_both; mixed.release_both;
    #1 show("release both");
    x = 2;
    #1 show("change");
  end
endmodule

// CHECK: start: 11 12, 11 12, 3 11
// CHECK-NEXT: force one: 5 12, 5 12, 5 11
// CHECK-NEXT: release one: 21 12, 21 12, 5 11
// CHECK-NEXT: force both: 5 6, 5 6, 5 6
// CHECK-NEXT: release both: 31 32, 31 32, 5 31
// CHECK-NEXT: change: 32 33, 32 33, 5 32
