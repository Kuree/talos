// RUN: talos --compile-threads=1 %s -O3 -o %t
// RUN: %t | FileCheck %s
// RUN: talos --compile-threads=1 %s -O3 --native-scheduler=generic -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --compile-threads=1 %s --execution-tier=bytecode -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The object selects the method that a virtual call runs (IEEE 1800-2023
// 8.20, 8.22). What the method does to a variable that is passed by reference
// (13.5.2) or that it names itself is done by the calling process. The clock
// edge changes a trigger, and a process that waits for the trigger reads
// `count` before the nonblocking assignments of the same edge change it
// (4.4.2.4, 10.4.2).
class base;
  virtual function automatic void tick(ref bit value);
  endfunction
  virtual function automatic int read(const ref int value);
    return 0;
  endfunction
  virtual function automatic int read_named();
    return 0;
  endfunction
endclass

class left extends base;
  virtual function automatic void tick(ref bit value);
    value = !value;
  endfunction
  virtual function automatic int read(const ref int value);
    return value;
  endfunction
  virtual function automatic int read_named();
    return top.count;
  endfunction
endclass

class right extends left;
  virtual function automatic void tick(ref bit value);
    super.tick(value);
  endfunction
  virtual function automatic int read_named();
    return super.read_named() + 1;
  endfunction
endclass

module top;
  bit clk, trigger;
  int count, passed, named;
  base object;
  left first = new;
  right second = new;

  initial begin
    object = first;
    #42 object = second;
  end
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 3;
  always @(posedge clk) object.tick(trigger);
  always @(trigger) begin
    passed += object.read(count);
    named += object.read_named();
  end

  // Eight edges read 0, 3, ..., 21. The last four are after the change of the
  // object, whose second method adds one.
  initial #79 begin
    // CHECK: passed 84 named 88
    $display("passed %0d named %0d", passed, named);
    $finish(0);
  end
endmodule
