// RUN: talos -O2 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.3: the condition of a wait statement that writes, here by
// counting its calls or by the loop variable of its function, is evaluated once
// for each change that it depends on. Two processes whose conditions write what
// the other one's reads do not wake each other for ever, and a condition depends
// on a variable that it writes too.

class Queue;
  int polls = 0, level = 0;
  function bit has(int count);
    polls++;
    return level >= count;
  endfunction
endclass

module top;
  int calls = 0, v = 0, w = 0;
  integer i;
  logic [7:0] level = 0;
  logic stop = 0;
  Queue queue = new;

  function bit ready(int count);
    calls++;
    return level >= count;
  endfunction

  function any(input [7:0] value);
    begin
      any = 0;
      for (i = 0; i < 8; i = i + 1)
        if (value[i]) any = 1;
    end
  endfunction

  initial begin wait (any(level)); $display("%0t any", $time); end
  initial begin wait (any(level)); $display("%0t any", $time); end
  initial begin wait (ready(3)); $display("%0t ready 3", $time); end
  initial begin wait (ready(5)); $display("%0t ready 5", $time); end
  initial begin wait (queue.has(3)); $display("%0t has 3", $time); end
  initial begin wait (queue.has(5)); $display("%0t has 5", $time); end
  initial begin wait (v++ > 3); $display("%0t v++", $time); end
  initial begin wait (++w > 3 || stop); $display("%0t ++w", $time); end

  initial begin
    #1 level = 1; queue.level = 1;
    #1 level = 3; queue.level = 3;
    #1 level = 5; queue.level = 5;
    #1 v = 10;
    #1 w = 10;
    #1 $display("done");
    $finish;
  end
endmodule

// CHECK: 1 any
// CHECK: 1 any
// CHECK-DAG: 2 ready 3
// CHECK-DAG: 2 has 3
// CHECK-DAG: 3 ready 5
// CHECK-DAG: 3 has 5
// CHECK: 4 v++
// CHECK: 5 ++w
// CHECK: done
