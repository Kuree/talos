// The memory of class objects and queues that are no longer used serves new
// ones: the process does not grow with the number of evaluations.
// REQUIRES: system-linux

// RUN: talos -O3 %s -o %t
// RUN: ulimit -v 500000 && %t | FileCheck %s

module top;
  class node;
    string text;
    function new(string value);
      text = {value, "!"};
    endfunction
  endclass
  int value, count;
  function automatic string describe(int number);
    node object;
    string parts[$];
    repeat (4) begin
      object = new("abc");
      parts.push_back({object.text, $sformatf("%0d", number)});
    end
    return {parts[0], parts[3], {20{"abcdefgh"}}};
  endfunction
  always @(describe(value)) count++;
  initial begin
    repeat (20000) #1 value++;
    // CHECK: 20000
    #1 $display("%0d", count);
    $finish;
  end
endmodule
