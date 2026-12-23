// RUN: talos --top=top -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --top=top -O0 --vpi=read %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A port of an array type is a continuous assignment (IEEE 1800-2023
// 23.3.3.2): what a module does with its own port does not change the variable
// outside, and a process that writes the one and reads the other in one step
// reads the value from before the assignment.

module pushes(input var int q[$]);
  initial begin
    #1 q.push_back(9);
    #1 $display("own push: %p", q);
    #2 $display("next change: %p", q);
  end
endmodule

module forces(input var int q[$]);
  initial begin
    #1 force q = '{7};
    #1 $display("forced: %p", q);
    release q;
    #2 $display("released: %p", q);
  end
endmodule

module reads(input var int q[$]);
  initial #4 $display("other reader: %p", q);
endmodule

// 7.10.3, 13.5.2: each assignment of the whole port makes a reference to an
// element outdated; it keeps the element that it had.
module holds(input var int q[$]);
  task automatic show(const ref int x);
    #3 $display("held element: %0d", x);
  endtask
  initial #1 show(q[0]);
endmodule

module both(input var int q[$], output var int o[$]);
  initial begin
    #1 o.push_back(1);
    $display("both, at once: %0d", q.size());
    #1 $display("both, later: %0d", q.size());
  end
endmodule

module called(input var int q[$]);
  function void show(string when_);
    $display("called, %s: %0d", when_, q.size());
  endfunction
endmodule

// The outer port is a net that is the variable, the inner one has a copy.
module outer_net(input int q[$]);
  called_net u_first(q);
  called_net u_second(q);
endmodule

module called_net(input int q[$]);
  function int size();
    return q.size();
  endfunction
endmodule

module initialized(output var int o[$] = '{5, 6});
  initial #1 $display("inner: %p", o);
endmodule

// A program writes the variable in the Reactive region, which completes before
// the port of another module gets the value (4.5, 24.3.1): an action block of
// this time step still reads the old one.
program from_program(input bit clk, output int p[$]);
  initial forever begin
    @(posedge clk);
    p = {p, 1};
  end
endprogram

module after_program(input var int q[$], input bit clk);
  assert property (@(posedge clk) 1) begin
    $display("in the action: %0d", q.size());
    #0 $display("after zero delay: %0d", q.size());
  end
endmodule

module top;
  int q[$], b[$], c[$], o[$];
  pushes u_pushes(q);
  forces u_forces(q);
  reads u_reads(q);
  holds u_holds(q);
  both u_both(b, b);
  called u_called(c);
  initialized u_initialized(o);
  outer_net u_outer(c);

  bit clk;
  int v[$];
  from_program u_program(clk, v);
  after_program u_after(v, clk);
  initial #3 clk = 1;

  initial begin
    q = '{1, 2};
    #3 q[0] = 3;
  end
  initial begin
    #1 c.push_back(1);
    u_called.show("at once");
    #1 u_called.show("later");
    $display("nets: %0d %0d", u_outer.u_first.size(), u_outer.u_second.size());
  end
  initial #1 $display("outer: %p", o);
  initial #5 $display("variable: %p", q);

  // CHECK-DAG: in the action: 0
  // CHECK-DAG: after zero delay: 0
  // CHECK-DAG: own push: '{1, 2, 9}
  // CHECK-DAG: next change: '{3, 2}
  // CHECK-DAG: forced: '{7}
  // CHECK-DAG: released: '{3, 2}
  // CHECK-DAG: other reader: '{3, 2}
  // CHECK-DAG: held element: 1
  // CHECK-DAG: both, at once: 0
  // CHECK-DAG: both, later: 1
  // CHECK-DAG: called, at once: 0
  // CHECK-DAG: called, later: 1
  // CHECK-DAG: nets: 1 1
  // CHECK-DAG: inner: '{5, 6}
  // CHECK-DAG: outer: '{5, 6}
  // CHECK-DAG: variable: '{3, 2}
endmodule
