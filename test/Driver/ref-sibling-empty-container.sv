// RUN: talos -O3 %s -o %t && %t 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s

// IEEE 1800-2023 7.8.7, 7.10.3, 13.5.2: storing an empty array into a sibling
// member of a row publishes only that slot and leaves live references into
// other container members of the same row attached.
module top;
  typedef struct { int a[int]; int q[$]; int d[]; } row_t;
  typedef struct { int a[$]; int q[$]; } qrow_t;

  row_t dyn[], map[int], queue[$], blank;
  qrow_t qdyn[];

  task automatic bump_dyn_q(ref int x);
    dyn[0].q = {};
    x += 11;
    $write("dyn_q %0d ", x);
  endtask

  task automatic bump_dyn_d(ref int x);
    dyn[0].d = new[0];
    x += 5;
    $write("dyn_d %0d ", x);
  endtask

  task automatic bump_map(ref int x);
    map[0].q = {};
    x += 11;
    $write("map %0d ", x);
  endtask

  task automatic bump_queue(ref int x);
    queue[0].q = {};
    x += 11;
    $write("queue %0d ", x);
  endtask

  task automatic bump_qref(ref int x);
    qdyn[0].q = {};
    x += 11;
    $write("qref %0d ", x);
  endtask

  initial begin
    // CHECK-NOT: warning
    // CHECK: dyn_q 18 18 0
    dyn = new[1];
    dyn[0].a[0] = 7;
    bump_dyn_q(dyn[0].a[0]);
    $display("%0d %0d", dyn[0].a[0], dyn[0].q.size());

    // CHECK-NEXT: dyn_d 23 23 0
    bump_dyn_d(dyn[0].a[0]);
    $display("%0d %0d", dyn[0].a[0], dyn[0].d.size());

    // CHECK-NEXT: map 18 18 0
    map[0].a[0] = 7;
    bump_map(map[0].a[0]);
    $display("%0d %0d", map[0].a[0], map[0].q.size());

    // CHECK-NEXT: queue 18 18 0
    queue.push_back(blank);
    queue[0].a[0] = 7;
    bump_queue(queue[0].a[0]);
    $display("%0d %0d", queue[0].a[0], queue[0].q.size());

    // CHECK-NEXT: qref 18 18 0
    qdyn = new[1];
    qdyn[0].a = '{7};
    bump_qref(qdyn[0].a[0]);
    $display("%0d %0d", qdyn[0].a[0], qdyn[0].q.size());
  end
endmodule
