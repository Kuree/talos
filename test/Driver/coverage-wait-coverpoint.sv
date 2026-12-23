// RUN: talos --execution-tier=native -O3 %s -o %t.exe 2>&1 | FileCheck %s --check-prefix=COMPILE --allow-empty
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.4.3, 19.8: a wait may read the coverage of one coverpoint
// or cross. Neither has a value, and asking for the type of one reported an
// error that did not stop the compiler.
// COMPILE-NOT: error
module top;
  int value;
  covergroup group;
    point: coverpoint value { bins each_[] = {[0:3]}; }
    other: coverpoint value { bins each_[] = {[0:1]}; }
    both: cross point, other;
  endgroup
  group cover_ = new;

  initial begin
    wait (cover_.point.get_inst_coverage() >= 50);
    $display("%0t instance", $time);
  end
  initial begin
    wait (cover_.point.get_coverage() >= 75);
    $display("%0t type", $time);
  end
  initial begin
    wait (cover_.both.get_inst_coverage() >= 25);
    $display("%0t cross %0d", $time, cover_.both.option.weight);
  end

  initial begin
    #1 cover_.sample();
    #1 value = 1;
    cover_.sample();
    #1 value = 2;
    cover_.sample();
    #1 $finish(0);
  end
endmodule

// CHECK-DAG: 2 cross 1
// CHECK-DAG: 2 instance
// CHECK: 3 type
