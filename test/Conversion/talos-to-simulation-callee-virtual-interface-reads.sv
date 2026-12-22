// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 25.9: a member reached through a virtual interface handle is
// the member of whichever instance the handle selects. always_comb is
// sensitive to what a function it calls reads (9.2.2.2.1), and a wait
// condition is evaluated again when what a function it calls reads changes
// (9.4.2): both watch the member in every instance, also when only the
// function reaches it. A member the function writes whole is not an input of
// always_comb (9.2.2.2.1(b)).

interface I;
  logic [3:0] w;
  logic [7:0] x;
endinterface

module top;
  I a();
  I b();
  virtual I v;
  initial v = a;

  function automatic void g();
    if (v != null) begin
      v.w[1] = !v.w[0];
      v.x = v.x + 8'd1;
    end
  endfunction
  always_comb g();

  function automatic logic r();
    return v.w[0];
  endfunction
  initial begin
    #1 wait (r() == 1);
    $display("ok");
  end
endmodule

// The always_comb process watches the handle, which the function reads but
// does not write, and in both instances w[0], which is the part of w that the
// function reads (11.5.3), but not x.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.call @unit_1(%arg0)
// CHECK-COUNT-2: simulation.ref.extract %{{[0-9]+}} from 0 : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: simulation.suspend.any %arg1, %{{[0-9]+}}, %{{[0-9]+}}, {{.*}} edges [0, 0, 0] to {{.*}} : !simulation.ref<!simulation.virtual_interface<{{[^>]*}}>>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>,

// The wait condition's observer watches the handle and w in both instances.
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %{{[0-9]+}}, %{{[0-9]+}}, %{{[0-9]+}} : !simulation.ref<!simulation.virtual_interface<{{[^>]*}}>>, !simulation.ref<!simulation.virtual_interface<{{[^>]*}}>>, !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>, !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>, !simulation.managed_watch)
