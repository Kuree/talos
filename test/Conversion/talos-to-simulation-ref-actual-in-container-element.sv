// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 13.5.2: a ref actual can be an element of a fixed array or a
// member inside an element of a queue, dynamic or associative array, or inside
// a class property. The task takes an argument reference, and the actual is a
// path to the element in place, instead of the call being refused as "task ref
// actual must be directly addressable" or "ref actual type must exactly match
// the formal type". An output actual is written back through the same path
// (13.5.1). So is a property named inside a method, through its implicit this.

interface bus;
  int sig;
endinterface

module top;
  typedef int quad_t[4];
  typedef struct { int f[3]; } holder_t;
  class C;
    int a[2];
  endclass
  quad_t q[$];
  holder_t sq[$];
  C c = new;
  bus b();
  virtual bus vb = b;

  task automatic bump(ref int r);
    r = r + 5;
  endtask

  task automatic set(output int r);
    r = 9;
  endtask

  task automatic later(ref int r);
    #1 r = r + 100;
  endtask

  class D;
    int x;
    task run();
      fork
        later(x);
      join_none
    endtask
  endclass
  D d = new;

  initial begin
    q.push_back('{1, 2, 3, 4});
    sq.push_back('{f: '{7, 8, 9}});
    bump(q[0][1]);
    bump(sq[0].f[2]);
    bump(c.a[1]);
    bump(vb.sig);
    set(q[0][3]);
    d.run();
  end
endmodule

// The property named inside the method is reached through its handle.
// CHECK-LABEL: simulation.func private @unit_5.fork.
// CHECK: %[[OWN:.+]] = simulation.class.field_ref %arg1
// CHECK-NEXT: %[[OWN_REF:.+]] = simulation.argument_ref.from_managed %[[OWN]] : !simulation.managed_ref<i32, {{.+}}> -> !simulation.argument_ref<i32>
// CHECK-NEXT: simulation.task.call @unit_4(%arg0, %[[OWN_REF]])

// The task bodies, inlined here, read and write each element in place.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: %[[QUAD:.+]] = simulation.reference_path.index
// CHECK: %[[QUAD_REF:.+]] = simulation.argument_ref.from_path %[[QUAD]]
// CHECK: %[[INT:.+]] = simulation.reference_path.aggregate_element %arg0, %[[QUAD_REF]], %c1_i64
// CHECK: %[[INT_REF:.+]] = simulation.argument_ref.from_path %[[INT]] : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
// CHECK: %[[OLD:.+]] = simulation.argument_ref.load %[[INT_REF]]
// CHECK: %[[NEW:.+]] = arith.addi %[[OLD]]
// CHECK: simulation.argument_ref.store %[[NEW]] to %[[INT_REF]]
// CHECK: %[[HOLDER:.+]] = simulation.reference_path.index
// CHECK: %[[HOLDER_REF:.+]] = simulation.argument_ref.from_path %[[HOLDER]]
// CHECK: %[[MEMBER:.+]] = simulation.reference_path.aggregate_slice %arg0, %[[HOLDER_REF]]
// CHECK: %[[MEMBER_REF:.+]] = simulation.argument_ref.from_path %[[MEMBER]]
// CHECK: %[[FIELD:.+]] = simulation.reference_path.aggregate_element %arg0, %[[MEMBER_REF]], %c2_i64
// CHECK: %[[FIELD_REF:.+]] = simulation.argument_ref.from_path %[[FIELD]]
// CHECK: %[[FIELD_OLD:.+]] = simulation.argument_ref.load %[[FIELD_REF]]
// CHECK: %[[FIELD_NEW:.+]] = arith.addi %[[FIELD_OLD]]
// CHECK: simulation.argument_ref.store %[[FIELD_NEW]] to %[[FIELD_REF]]
// CHECK: %[[PROPERTY:.+]] = simulation.class.field_ref
// CHECK: %[[PROPERTY_REF:.+]] = simulation.argument_ref.from_managed %[[PROPERTY]]
// CHECK: %[[ENTRY:.+]] = simulation.reference_path.aggregate_element %arg0, %[[PROPERTY_REF]], %c1_i64
// CHECK: %[[ENTRY_REF:.+]] = simulation.argument_ref.from_path %[[ENTRY]]
// CHECK: %[[ENTRY_OLD:.+]] = simulation.argument_ref.load %[[ENTRY_REF]]
// CHECK: %[[ENTRY_NEW:.+]] = arith.addi %[[ENTRY_OLD]]
// CHECK: simulation.argument_ref.store %[[ENTRY_NEW]] to %[[ENTRY_REF]]
// CHECK: simulation.virtual_interface.scope
// CHECK: %[[SIGNAL_REF:.+]] = simulation.argument_ref.from_ref
// CHECK: %[[SIGNAL_OLD:.+]] = simulation.argument_ref.load %[[SIGNAL_REF]]
// CHECK: %[[SIGNAL_NEW:.+]] = arith.addi %[[SIGNAL_OLD]]
// CHECK: simulation.argument_ref.store %[[SIGNAL_NEW]] to %[[SIGNAL_REF]]
// The output is copied out to q[0][3] on return.
// CHECK: %[[LAST_QUAD:.+]] = simulation.reference_path.index
// CHECK: %[[LAST_QUAD_REF:.+]] = simulation.argument_ref.from_path %[[LAST_QUAD]]
// CHECK: %[[LAST:.+]] = simulation.reference_path.aggregate_element %arg0, %[[LAST_QUAD_REF]], %c3_i64
// CHECK: %[[LAST_REF:.+]] = simulation.argument_ref.from_path %[[LAST]]
// CHECK: simulation.argument_ref.store %c9_i32{{.*}} to %[[LAST_REF]]
