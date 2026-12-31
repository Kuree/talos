// RUN: talos -emit-sim %s -o - | FileCheck %s

// Only the explicit wait needs the signals behind the virtual interface.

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

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.call @unit_1(%arg0)
// CHECK: simulation.suspend.change %arg1 to

// The wait condition's observer watches the handle and w in both instances.
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %{{[0-9]+}}, %{{[0-9]+}}, %{{[0-9]+}} : !simulation.ref<!simulation.virtual_interface<{{[^>]*}}>>, !simulation.ref<!simulation.virtual_interface<{{[^>]*}}>>, !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>, !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>, !simulation.managed_watch)
