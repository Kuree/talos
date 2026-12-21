// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 13.5.2: a ref actual is passed in place also where the
// subroutine is a static class task, a task called through a virtual
// interface, or a task that is passed a ref formal of another subroutine.

interface bus;
  task automatic later(ref int r);
    #1 r = r + 100;
  endtask
endinterface

module top;
  bus b0();
  bus b1();
  int m = 3;
  int q[$] = '{1, 2};

  task automatic inner(ref int r);
    #1 r = r + 100;
  endtask
  task automatic middle(ref int r);
    inner(r);
    r = r + 1000;
  endtask
  task automatic outer(ref int r);
    middle(r);
    r = r + 10000;
  endtask

  class D;
    int y = 2;
    static task automatic add(ref int r);
      #1 r = r + 7;
    endtask
    task run(virtual bus v);
      v.later(y);
      add(y);
    endtask
    task pass(ref int r);
      inner(r);
    endtask
  endclass
  D d = new;

  initial begin
    outer(d.y);
    outer(q[1]);
    outer(m);
    $display("%0d %0d %0d", d.y, q[1], m);
    d.y = 0;
    d.run(b0);
    d.run(b1);
    b0.later(m);
    d.pass(q[0]);
    D::add(m);
    $display("%0d %0d %0d", d.y, q[0], m);
  end
endmodule

// CHECK: 11102 11102 11103
// CHECK-NEXT: 214 101 11210
