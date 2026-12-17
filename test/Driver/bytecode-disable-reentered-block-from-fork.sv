// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a block ends every activation of it and
// every activity those enabled. A fork child of the block that has entered
// the block again itself ends with the outer activation, instead of going on
// after the inner one, whether it runs the disable (self) or another process
// does (other). The process that entered the outer activation goes on after
// the block; 9.7: the child is KILLED. Without a fork (recurse) the process
// goes on after the outer activation as well.

// CHECK: self t=1 outer=1 inner=0 child=0
// CHECK: other t=1 outer=1 inner=0 child=0
// CHECK: recurse t=2 outer=1 inner=0 after=0
// CHECK: end inner=0 0 child=0 0 KILLED KILLED
module top;
  int selfInner = 0, selfChild = 0, otherInner = 0, otherChild = 0;
  int inner = 0, after = 0;
  process selfProcess, otherProcess;

  task automatic self(int depth);
    begin : block
      if (depth == 0) begin
        fork
          begin
            selfProcess = process::self();
            self(1);
            selfChild = 1;
          end
        join
      end else begin
        #1 disable self.block;
      end
    end
    if (depth != 0) selfInner = 1;
    else
      $display("self t=%0t outer=1 inner=%0d child=%0d", $time, selfInner,
               selfChild);
  endtask

  task automatic other(int depth);
    begin : block
      if (depth == 0) begin
        fork
          begin
            otherProcess = process::self();
            other(1);
            otherChild = 1;
          end
        join
      end else begin
        #5;
      end
    end
    if (depth != 0) otherInner = 1;
    else
      $display("other t=%0t outer=1 inner=%0d child=%0d", $time, otherInner,
               otherChild);
  endtask

  task automatic recurse(int depth);
    begin : block
      if (depth == 0) begin
        recurse(1);
        after = 1;
      end else begin
        #2 disable top.recurse.block;
      end
    end
    if (depth != 0) inner = 1;
    else
      $display("recurse t=%0t outer=1 inner=%0d after=%0d", $time, inner,
               after);
  endtask

  initial self(0);
  initial recurse(0);
  initial #0 other(0);
  initial begin
    #1;
    #0;
    #0 disable other.block;
  end
  initial
    #10 $display("end inner=%0d %0d child=%0d %0d %s %s", selfInner, otherInner,
                 selfChild, otherChild, selfProcess.status().name(),
                 otherProcess.status().name());
endmodule
