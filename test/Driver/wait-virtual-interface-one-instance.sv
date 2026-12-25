// RUN: talos -O2 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A wait for a member of a virtual interface ends when the member changes, also
// where the design has one instance that the handle can select (IEEE 1800-2023
// 9.4.3, 25.9). So does one for an element of a ref argument (13.5.2).
// CHECK: member 10
// CHECK-NEXT: either 10
// CHECK-NEXT: element 10
// CHECK-NEXT: argument 10
// CHECK-NEXT: method 10
// CHECK-NEXT: clocking 12
// CHECK-NEXT: reference 10
interface bus (input bit clk);
  logic [7:0] v = 0;
  clocking cb @(posedge clk);
    input v;
  endclocking
endinterface

module wait_virtual_interface_one_instance;
  bit clk;
  bus b (clk);
  virtual bus vif = b;
  virtual bus list[2] = '{b, b};
  bit other;
  time at[7];
  bit matrix[2][2];

  class monitor;
    virtual bus vif;
    static int row;
    task by_reference(ref bit m[2][2]);
      wait (m[row][1]);
      at[6] = $time;
    endtask
    task run();
      wait (vif.v == 1);
      at[4] = $time;
    endtask
  endclass
  monitor m;

  task automatic watch(virtual bus vif);
    wait (vif.v inside {1, 7});
    at[3] = $time;
  endtask

  always #4 clk = !clk;
  initial begin wait (vif.v == 1); at[0] = $time; end
  initial begin wait (other || vif.v == 1); at[1] = $time; end
  initial begin wait (list[!other].v == 1); at[2] = $time; end
  initial #1 watch(vif);
  initial begin
    m = new;
    m.vif = vif;
    fork
      m.run();
      m.by_reference(matrix);
    join
  end
  initial begin wait (vif.cb.v === 1); at[5] = $time; end

  initial begin
    #5 b.v = 3;
    #5 b.v = 1;
    matrix[0][1] = 1;
    #20;
    $display("member %0d", at[0]);
    $display("either %0d", at[1]);
    $display("element %0d", at[2]);
    $display("argument %0d", at[3]);
    $display("method %0d", at[4]);
    $display("clocking %0d", at[5]);
    $display("reference %0d", at[6]);
    $finish;
  end
endmodule
