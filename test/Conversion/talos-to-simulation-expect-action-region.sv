// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 16.17, 4.4.2.6: the process resumes after the Observed
// region (9), moves to Reactive (10) for the code of its action block and then
// back to its own region. An empty action does not move it.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.event {{.*}}resume_region = 9 : i32
// CHECK: simulation.suspend.await {{.*}} to ^[[ACTION:bb[0-9]+]]({{.*}}resume_region = 10 : i32
// CHECK: simulation.suspend.event {{.*}}resume_region = 9 : i32
// CHECK: ^[[ACTION]](%[[MONITOR:.*]]: !simulation.process):
// CHECK: simulation.display
// CHECK-NEXT: simulation.suspend.await %[[MONITOR]] to ^{{bb[0-9]+}} <{site = {{[^,]*}}>
// CHECK-NOT: simulation.suspend
// CHECK: simulation.finish
// A jump out of the action also moves the process back first.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.await %{{.*}} to ^[[BROKEN:bb[0-9]+]] <{site = {{[^,]*}}>
// CHECK: ^[[BROKEN]]:
// CHECK-NOT: simulation.suspend
// CHECK: simulation.finish
// CHECK: simulation.suspend.await %{{.*}} to ^[[CONTINUED:bb[0-9]+]] <{site = {{[^,]*}}>
// CHECK: ^[[CONTINUED]]:
// CHECK-NEXT: cf.br ^
module top (input bit clk, a);
  initial begin
    expect (@(posedge clk) a) $display("passed"); else;
    expect (@(posedge clk) a);
    $finish;
  end
  initial begin
    forever expect (@(posedge clk) a) break; else continue;
    $finish;
  end
endmodule
