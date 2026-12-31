// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 11.5.3: a read in code that never runs
// wakes the block for the same changes as one that runs: those in the arrays
// that a structure or fixed array holds, those of one element of an array, and
// those of a static property (8.9) or a field of the running object (8.11).
// Each pair counts the runs of a live and of a dead read.
module top;
  typedef struct {int a; int q[$]; string n;} S;
  class C;
    static int count;
    int q[$]='{0};
    int runs[2];
    task watch();
      fork
        forever @* begin if (1) void'($sformatf("%0d",this.q[0])); runs[0]++; end
        forever @* begin if (0) void'($sformatf("%0d",this.q[0])); runs[1]++; end
      join_none
    endtask
  endclass
  S s, rows[2];
  int q[$]='{1,2}, i;
  C c=new;
  int runs[12], old[12];
  always_comb begin if (1) void'($sformatf("%p",s)); runs[0]++; end
  always_comb begin if (0) void'($sformatf("%p",s)); runs[1]++; end
  always_comb begin if (1) void'($sformatf("%0d",s.q[0])); runs[2]++; end
  always_comb begin if (0) void'($sformatf("%0d",s.q[0])); runs[3]++; end
  always_comb begin if (1) void'($sformatf("%0d",rows[i].q[0])); runs[4]++; end
  always_comb begin if (0) void'($sformatf("%0d",rows[i].q[0])); runs[5]++; end
  always_comb begin if (1) void'($sformatf("%0d",q[0])); runs[6]++; end
  always_comb begin if (0) void'($sformatf("%0d",q[0])); runs[7]++; end
  always_comb begin if (1) void'($sformatf("%0d",c.count)); runs[8]++; end
  always_comb begin if (0) void'($sformatf("%0d",c.count)); runs[9]++; end
  task automatic show(string what);
    int now[12];
    #1 runs[10]=c.runs[0];
    runs[11]=c.runs[1];
    foreach (now[k]) now[k]=runs[k]-old[k];
    old=runs;
    $display("%s: %0d%0d %0d%0d %0d%0d %0d%0d %0d%0d %0d%0d",what,now[0],now[1],
             now[2],now[3],now[4],now[5],now[6],now[7],now[8],now[9],now[10],
             now[11]);
  endtask
  initial begin
    c.watch(); show("start");
    s.q.push_back(3); show("s.q size");
    s.q[0]=4; show("s.q[0]");
    s.q.push_back(4); show("s.q[1]");
    s.a=1; show("s.a");
    rows[1].q.push_back(1); show("rows[1].q size");
    rows[1].q[0]=2; show("rows[1].q[0]");
    q[0]=5; show("q[0]");
    q[1]=5; show("q[1]");
    C::count=1; show("count");
    c.q[0]=1; show("c.q[0]");
    $finish(0);
  end
endmodule
// CHECK: start: 11 11 11 11 11 00
// CHECK-NEXT: s.q size: 11 11 00 00 00 00
// CHECK-NEXT: s.q[0]: 11 11 00 00 00 00
// CHECK-NEXT: s.q[1]: 11 00 00 00 00 00
// CHECK-NEXT: s.a: 11 00 00 00 00 00
// CHECK-NEXT: rows[1].q size: 00 00 11 00 00 00
// CHECK-NEXT: rows[1].q[0]: 00 00 11 00 00 00
// CHECK-NEXT: q[0]: 00 00 00 11 00 00
// CHECK-NEXT: q[1]: 00 00 00 00 00 00
// CHECK-NEXT: count: 00 00 00 00 11 00
// CHECK-NEXT: c.q[0]: 00 00 00 00 00 11
