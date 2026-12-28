// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.2.2: a string member's declared default is part of the
// struct type's default, so the simulation type carries it, quotes, commas,
// brackets and backslashes included, in arrays and nested structs too. A string is a managed handle rather than part of the
// default's bits, so a default of the type made in code stores the strings,
// and the root initializer stores them into static storage. A read of a
// member of an element that does not exist stores only that member's strings.

typedef struct { string s = "a,b]\"c"; string q[2] = '{"p,q", "r"}; int k = 3; } item_t;

typedef struct { item_t items[2]; string label = "outer"; } box_t;
typedef struct { string a; int k; } inner_t;
typedef struct { string q[2] = '{"x\",y", "]\"\\"}; inner_t n = '{"p\",1", 4}; } tricky_t;

class holder;
  item_t item;
endclass

module top;
  item_t fixed;
  box_t boxes[2];
  tricky_t tricky;
  int i = 5;
  initial begin
    holder h;
    h = new;
    $display("%s %s %s %s %s", fixed.s, h.item.q[0], h.item.s,
             boxes[i].items[1].s, tricky.n.a);
  end
endmodule

// CHECK: #simulation.field<name = "s", type = !simulation.string, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = "a,b]\22c", isSigned = false> : !simulation.string>, #simulation.field<name = "q", type = !simulation.unpacked_array<0 : 1 x !simulation.string>, ordinal = 1, packedOffset = 0, initializer = #simulation.frozen_constant<value = [#simulation.frozen_constant<value = "p,q", isSigned = false> : !simulation.string, #simulation.frozen_constant<value = "r", isSigned = false> : !simulation.string], isSigned = false> : !simulation.unpacked_array<0 : 1 x !simulation.string>>

// CHECK: #simulation.field<name = "q", type = !simulation.unpacked_array<0 : 1 x !simulation.string>, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [#simulation.frozen_constant<value = "x\22,y", isSigned = false> : !simulation.string, #simulation.frozen_constant<value = "]\22\\", isSigned = false> : !simulation.string], isSigned = false> : !simulation.unpacked_array<0 : 1 x !simulation.string>>, #simulation.field<name = "n", {{.*}} initializer = #simulation.frozen_constant<value = [#simulation.frozen_constant<value = "p\22,1", isSigned = false> : !simulation.string, #simulation.frozen_constant<value = [4 : i32, 0 : i32], isSigned = true> : i32]

// The root initializer stores the strings into `fixed` before the static
// variable initializers run.
// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: %[[FIXED:.*]] = simulation.context.storage %arg0[0]
// CHECK-NEXT: %[[S:.*]] = simulation.string.literal "a,b]\22c"
// CHECK-NEXT: %[[S_REF:.*]] = simulation.ref.subelement %[[FIXED]]{{\[\[}}0{{\]\]}}
// CHECK-NEXT: simulation.ref.store %[[S]] to %[[S_REF]]
// CHECK-NEXT: %[[P:.*]] = simulation.string.literal "p,q"
// CHECK-NEXT: %[[R:.*]] = simulation.string.literal "r"
// CHECK-NEXT: %[[Q:.*]] = simulation.aggregate.construct %[[P]], %[[R]]
// CHECK-NEXT: %[[Q_REF:.*]] = simulation.ref.subelement %[[FIXED]]{{\[\[}}1{{\]\]}}
// CHECK-NEXT: simulation.ref.store %[[Q]] to %[[Q_REF]]
// CHECK: simulation.random.initialization_enter
// CHECK-NEXT: simulation.call @unit_0(

// The missing element `boxes[i]` gives `items[1].s` the strings of an
// `item_t` default alone.
// CHECK-NOT: simulation.aggregate.create_strings {{.*}} : !simulation.unpacked_struct<[#simulation.field<name = "items"
// CHECK: %[[ITEM:.*]] = simulation.aggregate.default : !simulation.unpacked_struct<[#simulation.field<name = "s"
// CHECK-NEXT: %[[ITEM_STRINGS:.*]] = simulation.aggregate.create_strings %[[ITEM]]
// CHECK-NEXT: %[[MISSING:.*]] = simulation.aggregate.extract %[[ITEM_STRINGS]][0]
// CHECK-NEXT: cf.cond_br %{{.*}}, ^[[REST:bb[0-9]+]](%{{.*}} : !simulation.string), ^[[REST]](%[[MISSING]] : !simulation.string)

// CHECK-LABEL: simulation.func private @__talos_class_{{.*}}holder_implicit_new(
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default : !simulation.unpacked_struct<[#simulation.field<name = "s"
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_strings %[[DEFAULT]]
// CHECK: simulation.managed.store %[[CREATED]] to
