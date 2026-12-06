// RUN: talos --std=1800-2023 -emit-talos %s -o - | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The rand object's array elements participate in the outer solve. A mode
// change affects only the selected element (lrm-2023.txt:34395–34400,
// 34427–34430,36328–36350).
module top;
  class item;
    rand logic [7:0] data[4];
    constraint contents {
      foreach (data[i]) data[i] == 10 + i;
    }
  endclass

  class holder;
    rand item payload = new;
  endclass

  holder h = new;
  initial begin
    h.payload.data[1] = 11;
    h.payload.data[1].rand_mode(0);
    void'(h.randomize());
  end
endmodule

// CHECK: simulation.managed.is_null
// CHECK: %[[ARRAY:.*]] = simulation.class.field_ref %[[CHILD:[A-Za-z0-9_]+]][@{{[^]]+}}_field_0]
// CHECK: simulation.managed.load %[[ARRAY]] {{.*}} -> !simulation.unpacked_array
// CHECK: %[[MODES:.*]] = simulation.class.field_ref %[[CHILD]][@{{[^]]+}}_element_modes]
// CHECK: %[[DISABLED:.*]] = simulation.managed.load %[[MODES]] {{.*}} -> i4
// CHECK-NEXT: cf.br ^[[MERGE:bb[0-9]+]]({{.*}}, %[[DISABLED]] :
// CHECK: ^[[MERGE]]({{.*}}, %[[MERGED_MODES:[0-9]+]]: i4)
// CHECK: arith.xori %[[MERGED_MODES]], %{{[^ ]+}} : i4
// CHECK: simulation.managed.store {{.*}} : !simulation.unpacked_array
