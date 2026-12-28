// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 21.2.1.6: with %p an event prints in an implementation-
// dependent format, except that a null event prints the word null, alone or
// as an element of an aggregate or of a queue.

typedef struct { int a; event e; } item_t;

module top;
  event e;
  item_t item;
  event events[$];
  initial begin
    $display("%p", e);
    $display("%p", item);
    $display("%p", events);
  end
endmodule

// CHECK-DAG: %[[PATTERN:.*]] = simulation.bytes.constant "'{a:%p, e:%p}"
// CHECK-DAG: %[[NULL:.*]] = simulation.event.null
// CHECK: %[[IS_NULL:.*]] = simulation.event.equal %arg{{[0-9]+}}, %[[NULL]]
// CHECK: %[[NULL_TEXT:.*]] = simulation.string.literal "null"
// CHECK: %[[EVENT_TEXT:.*]] = simulation.string.literal "event"
// CHECK: cf.cond_br %[[IS_NULL]], ^[[SHOW:bb[0-9]+]](%[[NULL_TEXT]] : !simulation.string), ^[[SHOW]](%[[EVENT_TEXT]] : !simulation.string)
// CHECK: ^[[SHOW]](%[[TEXT:.*]]: !simulation.string):
// CHECK: simulation.display %arg0 to %{{.*}}(%{{.*}}, %[[TEXT]])
// CHECK: %[[MEMBER:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.event> -> !simulation.event
// CHECK: %[[MEMBER_NULL:.*]] = simulation.event.equal %[[MEMBER]], %[[NULL]]
// CHECK: cf.cond_br %[[MEMBER_NULL]], ^[[FORMAT:bb[0-9]+]]
// CHECK: ^[[FORMAT]](%[[MEMBER_TEXT:.*]]: !simulation.string):
// CHECK: simulation.string.output_format %arg0(%[[PATTERN]], %{{.*}}, %[[MEMBER_TEXT]])
// CHECK: %[[ENTRY:.*]] = simulation.container.read %{{.*}} : (!simulation.queue<!simulation.event, 0>, i64) -> !simulation.event
// CHECK: %[[ENTRY_NULL:.*]] = simulation.event.equal %[[ENTRY]], %{{.*}}
// CHECK: %[[ENTRY_NULL_TEXT:.*]] = simulation.string.literal "null"
// CHECK: %[[ENTRY_EVENT_TEXT:.*]] = simulation.string.literal "event"
// CHECK: cf.cond_br %[[ENTRY_NULL]], ^[[NEXT:bb[0-9]+]](%[[ENTRY_NULL_TEXT]] : !simulation.string), ^[[NEXT]](%[[ENTRY_EVENT_TEXT]] : !simulation.string)
