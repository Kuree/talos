// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 11.5.3, 15.5.3: q[i].triggered names all
// events in the queue, and q[0].triggered in always_comb only the first one. A
// trigger of a named event, a new event in an element and a new index wake the
// block.
module top;
  typedef struct {int a; event e;} S;
  event q[$], d[], m[string], a, b, x;
  S list[$];
  int i, runs[10], old[10];
  function automatic bit any(); return q[i].triggered; endfunction
  function automatic bit first(); return q[0].triggered; endfunction
  always_comb begin void'(q[0].triggered); runs[0]++; end
  always_comb begin void'(first()); runs[1]++; end
  always_comb begin void'(q[i].triggered); runs[2]++; end
  always_comb begin void'(any()); runs[3]++; end
  always_comb begin if (0) $display("%d",q[i].triggered); runs[4]++; end
  initial #0 forever @* begin void'(q[0].triggered); runs[5]++; end
  always_comb begin void'(d[1].triggered); runs[6]++; end
  initial #0 forever @* begin void'(d[i].triggered); runs[7]++; end
  always_comb begin void'(m[i ? "k" : "none"].triggered); runs[8]++; end
  always_comb begin void'(list[i].e.triggered); runs[9]++; end
  task automatic show(string what);
    int n[10];
    #1 foreach (n[k]) n[k]=runs[k]-old[k];
    old=runs;
    $display("%s: %0d%0d %0d%0d%0d %0d %0d%0d %0d %0d",what,n[0],n[1],n[2],
             n[3],n[4],n[5],n[6],n[7],n[8],n[9]);
  endtask
  initial begin
    S s;
    s.e=x;
    q='{a,b}; d='{a,b}; m["k"]=b; list='{s,s}; show("start");
    ->a; show("->a");
    ->b; show("->b");
    ->x; show("->x");
    q[1]=x; show("q[1]=x");
    ->b; show("->b");
    ->x; show("->x");
    q[0]=x; show("q[0]=x");
    ->a; show("->a");
    ->x; show("->x");
    i=1; show("i=1");
    q.delete(); d.delete(); show("delete");
    ->a; show("->a");
    $finish(0);
  end
endmodule
// CHECK: start:
// CHECK-NEXT: ->a: 11 111 1 01 0 0
// CHECK-NEXT: ->b: 00 111 1 11 1 0
// CHECK-NEXT: ->x: 00 000 0 00 0 1
// CHECK-NEXT: q[1]=x: 00 111 1 00 0 0
// CHECK-NEXT: ->b: 00 000 0 11 1 0
// CHECK-NEXT: ->x: 00 111 1 00 0 1
// CHECK-NEXT: q[0]=x: 11 111 1 00 0 0
// CHECK-NEXT: ->a: 00 000 0 01 0 0
// CHECK-NEXT: ->x: 11 111 1 00 0 1
// CHECK-NEXT: i=1: 00 111 0 01 1 1
// CHECK-NEXT: delete: 11 111 1 11 0 0
// CHECK-NEXT: ->a: 00 000 0 00 0 0
