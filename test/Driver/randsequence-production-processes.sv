// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The code blocks of a production may drive clocking outputs, fork processes
// and assign with an event control, also where a rule uses the production more
// than once (IEEE 1800-2023 18.17).
module top;
  logic [7:0] forced;
  bit never;
  event named;
  bit clk;
  int forked, nested;
  logic [7:0] q;
  wire [7:0] r;
  event ev, late;
  always #5 clk = !clk;
  clocking cb @(posedge clk);
    output r;
  endclocking
  always @late $display("%0t late", $time);
  initial begin
    randsequence(main)
      main : drive drive assign_later assign_later spawn spawn;
      drive : { cb.r <= 8'h5a; };
      assign_later : { q <= @(posedge clk) q + 8'd1; ->> @(posedge clk) late; };
      spawn : {
        fork
          forked++;
          begin
            #1 forked += 10;
            fork
              #1 nested++;
              q <= @(negedge clk) 8'h77;
            join_none
          end
        join
      };
    endsequence
    // CHECK: 2 22 1
    $display("%0t %0d %0d", $time, forked, nested);
    q = 3;
    #2;
    // CHECK-NEXT: 4 2
    $display("%0t %0d", $time, nested);
    // CHECK-NEXT: 5 late
    #2;
    // CHECK-NEXT: 6 5a xx
    $display("%0t %h %h", $time, r, q);
    #5;
    // CHECK-NEXT: 11 77
    $display("%0t %h", $time, q);
    in_task();
    $finish(0);
  end
  // In a task, and in a production of another randsequence.
  int count;
  task automatic in_task();
    randsequence(outer)
      outer : part part;
      part : {
        randsequence(inner)
          inner : leaf leaf;
          leaf : {
            fork
              #1 count++;
              q <= @(posedge clk) 8'h33;
            join_none
          };
        endsequence
      };
    endsequence
    #5;
    // CHECK-NEXT: 16 4 33
    $display("%0t %0d %h", $time, count, q);
    fork #1 count = 7; join_none
    randsequence(waits)
      waits : { wait (count == 7); };
    endsequence
    // CHECK-NEXT: 17 7
    $display("%0t %0d", $time, count);
    // Each use of a production has a force and an event wait of its own.
    randsequence(twice)
      twice : uses uses;
      uses : {
        force forced = count + 1;
        fork #1 count = count + 1; #2 -> named; join_none
        @(posedge never or named);
        $display("%0t %0d", $time, forced);
        release forced;
      };
    endsequence
    // CHECK-NEXT: 19 9
    // CHECK-NEXT: 21 10
  endtask
endmodule
