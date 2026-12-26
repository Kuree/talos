// RUN: talos --vpi=off --compile-threads=1 -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --vpi=read --compile-threads=1 -O3 %s -o %t.read
// RUN: %t.read | FileCheck %s
// RUN: talos --vpi=full --compile-threads=1 -O3 %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: talos --vpi=off --compile-threads=1 -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 10.6.1, 10.6.2: a force or an assign that a forked process
// executes holds until its release or deassign against the always block that
// assigns the variable at every edge. Such a process runs outside the compiled
// schedule, and the always block inside it.
class counter;
  bit unused = 0;
endclass

class forcer;
  task start();
    fork
      begin
        #7 force top.in_class = 0;
        #15 release top.in_class;
      end
    join_none
  endtask
endclass

program forcing;
  initial begin
    fork
      begin
        #7 force top.in_program = 0;
        #15 release top.in_program;
      end
    join_none
    #60;
  end
endprogram

module other;
  initial fork
    begin
      #7 force top.by_name = 0;
      #15 release top.by_name;
    end
  join_none
endmodule

module top;
  logic clk = 0;
  counter count = new;
  forcer object = new;
  logic in_fork = 0, in_task = 0, in_class = 0, in_program = 0, by_name = 0;
  logic assigned = 0, both = 0;
  bit two_state = 0;
  logic [99:0] wide = 0;
  logic high = 0, twice = 0;
  logic [1:0] low = 0;

  forcing p();
  other o();

  task automatic hold();
    #7 force in_task = 0;
    #15 release in_task;
  endtask

  function void set();
    assign assigned = 0;
    force two_state = 0;
  endfunction
  function void clear();
    deassign assigned;
    release two_state;
  endfunction

  initial forever #5 clk = ~clk;

  initial object.start();
  initial fork hold(); join_none
  initial fork
    begin
      #7 force in_fork = 0;
      #15 release in_fork;
    end
  join_none
  initial fork
    begin
      #7 force wide = 0;
      #15 release wide;
    end
  join_none
  initial fork
    begin
      #7 set();
      #15 clear();
    end
  join_none
  initial fork
    begin
      #7 assign both = 0;
      #5 force both = 1;
      #5 release both;
      #5 deassign both;
    end
  join_none

  // One release ends the force of a concatenation for the variable it names,
  // and the last force of two, whichever process executed them.
  initial fork
    begin
      #7 force {high, low} = 3'b001;
      #15 release low;
    end
  join_none
  initial fork #7 force twice = 0; join_none
  initial begin
    #12 force twice = 1;
    #10 release twice;
  end

  always @(clk) begin in_fork = ~in_fork; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin in_task = ~in_task; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin in_class = ~in_class; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin in_program = ~in_program; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin by_name = ~by_name; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin assigned = ~assigned; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin both = ~both; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin two_state = ~two_state; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin high = ~high; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin low = ~low; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin twice = ~twice; $write("%s", count.unused ? "-" : ""); end
  always @(clk) begin wide = ~wide; $write("%s", count.unused ? "-" : ""); end

  initial begin
    #3;
    repeat (7) begin
      $display("%0d: %b%b%b%b%b %b%b%b %b %b%b %b", $time, in_fork, in_task, in_class,
               in_program, by_name, assigned, two_state, wide[70], both,
               high, low, twice);
      #5;
    end
    $finish;
  end
endmodule

// CHECK: 3: 00000 000 0 000 0
// CHECK-NEXT: 8: 00000 000 0 001 0
// CHECK-NEXT: 13: 00000 000 1 001 1
// CHECK-NEXT: 18: 00000 000 0 001 1
// CHECK-NEXT: 23: 00000 000 0 001 1
// CHECK-NEXT: 28: 11111 111 1 010 0
// CHECK-NEXT: 33: 00000 000 0 001 1
