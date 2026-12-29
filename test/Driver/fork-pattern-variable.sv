// RUN: talos -O0 %s -o %t.o0.exe && %t.o0.exe | FileCheck %s
// RUN: talos -O3 %s -o %t.o3.exe && %t.o3.exe | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s.exe && %t.2s.exe | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir.exe && %t.vpir.exe | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif.exe && %t.vpif.exe | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen.exe && %t.gen.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc.exe && %t.bc.exe | FileCheck %s

// IEEE 1800-2023 9.3.2, 12.6: pattern variables bound inside a fork branch,
// nested fork, observer expression or intra-assignment event control belong
// to that outlined activation rather than capturing an unallocated parent slot.

module top;
  typedef union tagged {
    void Empty;
    int Valid;
  } opt_t;

  bit clk;
  always #5 clk = ~clk;

  opt_t u, v;
  int res[3];
  int x;

  initial begin
    u = tagged Valid 17;
    v = tagged Empty;
    x = 0;

    fork
      if (1'b1 matches .n) $display("basic %b", n);
    join

    fork
      if (32'd3 matches .a) begin
        fork
          if (32'd5 matches .b)
            $display("nested %0d %0d", a, b);
        join
      end
    join

    for (int i = 0; i < 3; i++) begin
      automatic int k = i;
      fork
        begin
          if (k matches .n) begin
            #(3 - n);
            res[n] = n * 10 + 1;
          end
        end
      join_none
    end
    wait fork;
    $display("loop %0d %0d %0d", res[0], res[1], res[2]);

    fork
      begin
        unique case (u) matches
          tagged Empty: $display("bad");
          tagged Valid .n:
            fork
              $display("ucase %0d", n);
            join
        endcase
      end
      begin
        #1;
        $display("cond %0d", 32'd6 matches .n ? n + 1 : 0);
      end
      begin
        wait (v matches tagged Valid .m ? (m == 9) : 0);
        $display("wait %0d", v matches tagged Valid .p ? p : -1);
      end
      begin
        x <= @(posedge clk iff (v matches tagged Valid .q ? (q == 9) : 0)) 44;
      end
      begin
        #6;
        v = tagged Valid 9;
        #10;
        $display("nba %0d", x);
      end
    join

    $finish(0);
  end
endmodule

// CHECK: basic 1
// CHECK-NEXT: nested 3 5
// CHECK-NEXT: loop 1 11 21
// CHECK-NEXT: ucase 17
// CHECK-NEXT: cond 7
// CHECK-NEXT: wait 9
// CHECK-NEXT: nba 44
