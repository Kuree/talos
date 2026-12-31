// RUN: talos -emit-sim %s | FileCheck %s

// The rows of a new array take copies of one default (IEEE 1800-2023 7.5.1),
// and the variable takes over an array that the statement builds. The value of
// an assignment that is used again stays apart from the variable. Where a
// process waits for the array, the variable keeps an equal one (9.4.2).

module top;
  typedef struct { int q[$] = '{1, 2}; } row_t;
  row_t rows[];
  int a[], b[], watched[], sum;
  always @* sum = watched[0];
  initial begin
    // CHECK: %[[ROWS:.*]] = simulation.container.create {{.*}}container_kind<dynamic_array>
    // CHECK: %[[QUEUE:.*]] = simulation.container.create {{.*}}container_kind<queue>
    // CHECK: %[[ROW:.*]] = simulation.aggregate.construct %[[QUEUE]]
    // CHECK: cf.br ^[[LOOP:bb[0-9]+]]
    // CHECK-NOT: simulation.container.clone
    // CHECK: simulation.ref.store %[[ROWS]]
    rows = new[4];
    // CHECK: %[[VALUE:.*]] = simulation.container.create
    // CHECK: %[[INNER:.*]] = simulation.container.clone %[[VALUE]]
    // CHECK: simulation.ref.store %[[INNER]]
    // CHECK: simulation.container.clone %[[VALUE]]
    // CHECK: %[[NEW:.*]] = simulation.container.create
    // CHECK: %[[OLD:.*]] = simulation.ref.load
    // CHECK: simulation.container.clone %[[NEW]], %[[OLD]] <{owned}>
    // CHECK: ^[[LOOP]](
    // CHECK-NOT: simulation.container.create
    // CHECK: simulation.container.write %[[ROWS]], {{.*}}, %[[ROW]]
    a = (b = new[3]);
    watched = new[2];
    $display("%0d %0d %0d", rows.size(), a.size(), b.size());
  end
endmodule
