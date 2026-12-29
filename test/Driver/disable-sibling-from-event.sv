// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7. Both activations of pause and the named
// block end at time 2. Only the evaluating child is killed.
// CHECK: 2 2 2 2 KILLED
module top;
  process waiter;
  int x, a, b, c, done;
  task automatic pause();
    #100;
  endtask
  function automatic int check(int v);
    if (v) begin
      disable sibling;
      disable pause;
      waiter.kill();
    end
    return v;
  endfunction
  initial begin
    fork
      begin waiter = process::self(); @(check(x)); end
      begin begin : sibling #100; end a = $time; end
      begin pause(); b = $time; end
      begin pause(); c = $time; end
    join
    done = $time;
  end
  initial begin
    #2 waiter.suspend();
    x = 1;
    waiter.resume();
    #1 $display("%0d %0d %0d %0d %s", a, b, c, done, waiter.status().name());
    $finish(0);
  end
endmodule
