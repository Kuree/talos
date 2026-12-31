// RUN: talos -emit-sim %s | FileCheck %s --implicit-check-not='plain.$release_epoch'

// IEEE 1800-2023 10.6.2: the release of a variable evaluates again what drives
// it, for which the driver waits for an epoch if its expression has a call. The
// bits that this gives a value without a delay keep the forced value until
// then; an ordinary release gives the other ones their value.

module leaf(input var int port);
endmodule

module top;
  int assigned, plain, late, data;
  logic [7:0] parts;
  assign #2 late = $time;
  assign parts[3:0] = $time;
  assign parts[7:4] = 5;
  leaf u(data + $time);
  initial begin
    assign assigned = $time;
    assign plain = data;
    release assigned;
    release plain;
    release late;
    release parts;
    release u.port;
  end
endmodule

// CHECK-DAG: simulation.storage.decl {{[0-9]+}} {{.*}}hierarchy "top.assigned.$release_epoch"
// CHECK-DAG: simulation.storage.decl {{[0-9]+}} {{.*}}hierarchy "top.late.$release_epoch"
// CHECK-DAG: simulation.storage.decl {{[0-9]+}} {{.*}}hierarchy "top.parts.$release_epoch"
// CHECK-DAG: simulation.storage.decl {{[0-9]+}} {{.*}}hierarchy "top.u.port.$release_epoch"

// The assign makes itself the owner of the variable. The release evaluates it
// again only if it is the owner.
// CHECK: simulation.dynamic_override [[ASSIGNED:%[a-z0-9]+]] = {{.*}} assign true claim true
// CHECK: cf.cond_br {{.*}}, [[KEEP:\^bb[0-9]+]]{{.*}}, [[RELEASE:\^bb[0-9]+]]
// CHECK: [[KEEP]]
// CHECK-NEXT: simulation.release_override [[ASSIGNED]] assign false reevaluated :
// CHECK: [[RELEASE]]
// CHECK: simulation.release_override [[ASSIGNED]] assign false :
// CHECK: [[OWNS:%[a-z0-9]+]] = arith.cmpi eq
// CHECK: [[STEP:%[a-z0-9]+]] = arith.extui [[OWNS]]
// CHECK: arith.addi {{.*}}, [[STEP]] : i64
// CHECK: simulation.ref.store
// The releases of `plain` and `late` give the value at once.
// CHECK-NOT: reevaluated
// CHECK: [[LOW:%[a-z0-9]+]] = simulation.ref.extract [[PARTS_REF:%[a-z0-9]+]] from 0 : {{.*}} -> !simulation.ref<!simulation.logic<4>>
// CHECK-NEXT: simulation.release_override [[LOW]] assign false reevaluated :
// CHECK-NEXT: simulation.release_override [[PARTS_REF]] assign false :
// CHECK: simulation.release_override [[PORT:%[a-z0-9]+]] assign false reevaluated :
// CHECK-NEXT: simulation.release_override [[PORT]] assign false :
