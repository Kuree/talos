// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 24.3: when all initial procedures within a program have
// reached their end, the program terminates all their descendant threads at
// once: a join_any child (p1), a thread forked in a module task the program
// called (p2), and the children of one initial procedure while another still
// runs (p3). The simulation ends when the last program has ended; then final
// procedures run.
// CHECK: 2 first
// CHECK-NEXT: 4 p3-child
// CHECK-NEXT: 6 task-child
// CHECK-NEXT: 8 p3-child
// CHECK-NEXT: 13 mod
// CHECK-NEXT: 20 final
// CHECK-NOT: {{.}}

module top;
  task automatic t();
    fork
      repeat (5) #5 $display("%0t task-child", $time);
    join_none
  endtask
  program p1;
    initial
      fork
        #2 $display("%0t first", $time);
        #8 $display("%0t join-any-child", $time);
      join_any
  endprogram
  program p2;
    initial begin
      #1 t();
      #7;
    end
  endprogram
  program p3;
    initial begin
      fork
        forever #4 $display("%0t p3-child", $time);
      join_none
      #1;
    end
    initial #10;
  endprogram
  program keep;
    initial #20;
  endprogram
  initial #13 $display("%0t mod", $time);
  // Bounds the run if the programs never end.
  initial #30 $finish;
  final $display("%0t final", $time);
endmodule
