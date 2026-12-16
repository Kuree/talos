// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.4.6: reading an element at an invalid index returns the
// default value. A read through a ref within an element of a queue, dynamic
// array or associative array reads that element's value. It stores no
// container through the reference and makes no path into one, which an
// invalid enclosing index would leave absent and end the simulation.

typedef int p2 [0:1];
typedef struct { int a; int b; } st;
typedef p2 fq [0:1][$];
typedef p2 fa [0:1][string];
typedef st fs [0:1][$];

module top;
  fq q; fa a; fs s;
  int i, j, k, y0, y1, y2;
  function automatic int rq(const ref fq r); return r[i][j][k]; endfunction
  function automatic int ra(const ref fa r); return r[i]["k"][k]; endfunction
  function automatic int rs(const ref fs r); return r[i][j].b; endfunction
  initial begin
    i = 5;
    y0 = rq(q);
    y1 = ra(a);
    y2 = rs(s);
    $display("%0d %0d %0d", y0, y1, y2);
  end
endmodule

// CHECK-LABEL: simulation.func private @
// CHECK-NOT: simulation.argument_ref.store
// CHECK-NOT: simulation.reference_path.index
// CHECK-NOT: simulation.reference_path.assoc
// CHECK: simulation.container.read
// CHECK-NOT: simulation.argument_ref.store
// CHECK-NOT: simulation.reference_path.index
// CHECK-NOT: simulation.reference_path.assoc
// CHECK: simulation.assoc.read
// CHECK-NOT: simulation.argument_ref.store
// CHECK-NOT: simulation.reference_path.index
// CHECK-NOT: simulation.reference_path.assoc
// CHECK: simulation.container.read
// CHECK-NOT: simulation.argument_ref.store
// CHECK-NOT: simulation.reference_path.index
// CHECK-NOT: simulation.reference_path.assoc
