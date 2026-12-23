// RUN: talos --top=top --vpi=off -emit-sim %s -o - | FileCheck %s
// RUN: talos --top=top --vpi=read -emit-sim %s -o - | FileCheck %s --check-prefix=VPI
// RUN: talos --top=top --vpi=full -emit-sim %s -o - | FileCheck %s --check-prefix=VPI

// A port of a queue, a dynamic array or an associative array is the variable
// it connects to where no process can tell this from a copy after each change
// (IEEE 1800-2023 4.7, 23.3.3.2). The instances named copy_* have a process
// that copies, the instances named same_* have none. With VPI each port has a
// variable of its own.

// CHECK-NOT: same_{{[^"]*}}$port_connection
// CHECK-DAG: "top.copy_push.$port_connection_0"
// CHECK-DAG: "top.copy_force.$port_connection_0"
// CHECK-DAG: "top.copy_force_actual.$port_connection_0"
// CHECK-DAG: "top.copy_held.$port_connection_0"
// CHECK-DAG: "top.copy_both.$port_connection_0"
// CHECK-DAG: "top.copy_hierarchical.$port_connection_0"
// CHECK-DAG: "top.copy_called.$port_connection_0"
// CHECK-DAG: "top.copy_static_init.$port_connection_0"
// CHECK-DAG: "top.copy_sampled_init.$port_connection_0"
// CHECK-DAG: "top.copy_output_init.$port_connection_0"
// CHECK-DAG: "top.copy_package.$port_connection_0"
// CHECK-DAG: "top.copy_action.$port_connection_0"
// CHECK-DAG: "top.copy_program.$port_connection_0"
// CHECK-DAG: "top.copy_from_program.$port_connection_0"
// CHECK-DAG: "top.copy_around_program.$port_connection_0"
// CHECK-DAG: "top.copy_interface.$port_connection_0"
// CHECK-DAG: "top.copy_expression.$port_connection_0"
// CHECK-DAG: "top.copy_class.$port_connection_0"
// CHECK-NOT: same_{{[^"]*}}$port_connection

// VPI-DAG: "top.same_input.$port_connection_0"
// VPI-DAG: "top.same_output.$port_connection_0"

package p;
  int shared[$];
endpackage

module reader(input var int q[$]);
  int n;
  always_comb begin
    n = q.size();
    foreach (q[i]) n += q[i];
  end
endmodule

module net_reader(input int q[$]);
  reader same_below(q);
endmodule

module writer(output var int o[$]);
  initial begin
    o.push_back(1);
    #1 o = '{1, 2, 3};
  end
endmodule

module outer_writer(output var int o[$]);
  writer same_below(o);
endmodule

module dynamic_reader(input var int d[], input var int a[string]);
  initial #1 $display(d.size(), a.num());
endmodule

module held_by_function(input var int q[$]);
  function automatic int get(const ref int x);
    return x;
  endfunction
  initial #1 $display(get(q[0]));
endmodule

module asserted(input var int q[$]);
  bit clk;
  assert property (@(posedge clk) q.size() >= $past(q.size()));
endmodule

module pushes(input var int q[$]);
  initial q.push_back(1);
endmodule

module forces(input var int q[$]);
  initial begin
    force q = '{1};
    #1 release q;
  end
endmodule

module holds(input var int q[$]);
  task automatic show(const ref int x);
    #2 $display(x);
  endtask
  initial #1 show(q[0]);
endmodule

module both(input var int q[$], output var int o[$]);
  initial begin
    o.push_back(1);
    $display(q.size());
  end
endmodule

module called(input var int q[$]);
  function void show();
    $display(q.size());
  endfunction
endmodule

module static_init(input var int q[$]);
  int n = q.size();
endmodule

module initialized(output var int o[$] = '{1});
endmodule

module names_package(input var int q[$]);
  initial begin
    p::shared.push_back(1);
    $display(q.size());
  end
endmodule

module has_class(input var int q[$]);
  class C;
    function int size();
      return q.size();
    endfunction
  endclass
endmodule

program prog(input var int q[$]);
  initial $display(q.size());
endprogram

interface intf(input var int q[$]);
endinterface

module bind_target(input bit clk);
  int q[$];
endmodule

bind bind_target reader same_bound(q);

// A program assigns its port to the variable in the Reactive region (24.3.1).
program writing_program(output var int o[$]);
  initial o.push_back(1);
endprogram

module around_program(output var int o[$]);
  writing_program below(o);
endmodule

module top;
  int q[$], o[$], o2[$], d[], a[string];
  bit clk;
  initial begin
    q.push_back(1);
    d = new[3];
    a["x"] = 1;
  end
  reader same_input(q);
  net_reader same_net(q);
  writer same_output(o);
  outer_writer same_output_2(o2);
  reader same_output_read(o2);
  dynamic_reader same_dynamic(d, a);
  held_by_function same_function(q);
  asserted same_asserted(q);
  reader same_array[3](q);
  for (genvar i = 0; i < 3; i++) begin : g
    reader same_loop(q);
  end

  pushes copy_push(q);
  forces copy_force(q);
  holds copy_held(q);

  int f[$];
  reader copy_force_actual(f);
  initial force f = '{1};

  int b[$];
  both copy_both(b, b);

  reader copy_hierarchical(q);
  initial $display(copy_hierarchical.q.size());

  called copy_called(q);
  initial copy_called.show();

  static_init copy_static_init(q);

  int s[$] = '{1, 2};
  asserted copy_sampled_init(s);
  reader same_init(s);

  int oi[$];
  initialized copy_output_init(oi);

  names_package copy_package(p::shared);

  int r[$];
  assert property (@(posedge clk) 0) else r.push_back(1);
  reader copy_action(r);

  prog copy_program(q);
  intf copy_interface(q);
  reader copy_expression(clk ? q : o);
  has_class copy_class(q);
  bind_target target(clk);

  // What a port of a module passes on is assigned in the Active region again.
  int w[$], x[$];
  writing_program writes_program(w);
  reader copy_from_program(w);
  around_program copy_around_program(x);
  reader same_after_program(x);
endmodule
