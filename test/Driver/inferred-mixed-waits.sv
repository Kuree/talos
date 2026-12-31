// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s

// One wait for a constant element of a queue, for a 2-state member of a packed
// union and for a variable (IEEE 1800-2023 9.2.2.2.1, 11.5.3). The member
// counts as changed only if its value after the conversion to 2-state does
// (6.11.2, 7.3.1), except for @*, which waits for all of q and u (9.4.2.2). A
// string element needs a computed comparison as well.
module top;
  typedef union packed {bit b; logic l;} U;
  int q[$]='{1,2}, x, y[4], runs[4], old[4];
  string names[$]='{"a","b"};
  U u;
  always_comb begin y[0]=q[0]+u.b+x; runs[0]++; end
  always_latch begin y[1]=q[0]+u.b+x; runs[1]++; end
  initial #0 forever @* begin y[2]=q[0]+u.b+x; runs[2]++; end
  always_comb begin y[3]=q[0]+u.b+x+names[0].len(); runs[3]++; end
  task automatic show(string what);
    #1 $display("%s: %0d %0d %0d %0d",what,runs[0]-old[0],runs[1]-old[1],
                runs[2]-old[2],runs[3]-old[3]);
    old=runs;
  endtask
  initial begin
    show("start");
    q[1]=5; show("q[1]");
    q[0]=5; show("q[0]");
    u.l=0; show("x to 0");
    u.l=1; show("0 to 1");
    u.l=1'bz; show("1 to z");
    x=1; show("x");
    q.push_front(5); show("same q[0]");
    names[0]="ccc"; show("names[0]");
    x=2; q[0]=9; u.l=1; show("all");
    $display("%0d %0d %0d %0d",y[0],y[1],y[2],y[3]);
    $finish(0);
  end
endmodule
// CHECK: start: 1 1 0 1
// CHECK-NEXT: q[1]: 0 0 1 0
// CHECK-NEXT: q[0]: 1 1 1 1
// CHECK-NEXT: x to 0: 0 0 1 0
// CHECK-NEXT: 0 to 1: 1 1 1 1
// CHECK-NEXT: 1 to z: 1 1 1 1
// CHECK-NEXT: x: 1 1 1 1
// CHECK-NEXT: same q[0]: 0 0 1 0
// CHECK-NEXT: names[0]: 0 0 0 1
// CHECK-NEXT: all: 1 1 1 1
// CHECK-NEXT: 12 12 12 15
