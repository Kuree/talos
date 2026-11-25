// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN --implicit-check-not=operation=simulation.file.flush < %t.plan
// RUN: %t.exe +output=%t.data | FileCheck %s

module native_eval_file_flush;
  bit clk;
  int fd, reader, cycle, sampled;
  string path;
  always #5 clk = ~clk;
  always @(posedge clk) $fflush();
  always @(posedge clk) cycle <= cycle + 1;
  always @(posedge clk) begin
    fork sampled <= cycle; join_none
  end

  initial begin
    if (!$value$plusargs("output=%s", path)) $fatal;
    fd = $fopen(path, "w");
    if (!fd) $fatal;
    for (int i = 0; i < 4; ++i) begin
      $fwrite(fd, "%c", 65 + i);
      #10;
      // A second stream sees the byte before the writer is closed (21.3.6).
      reader = $fopen(path, "r");
      if (!reader || $fseek(reader, i, 0) || $fgetc(reader) != 65 + i)
        $fatal(1, "unflushed byte at %0d", i);
      $fclose(reader);
    end
    $fclose(fd);
    $display("flushed %0d clock edges, previous count %0d", cycle, sampled);
    $finish;
  end
endmodule

// PLAN: eval executor inventory: tier1={{[1-9][0-9]*}}
// CHECK: flushed 4 clock edges, previous count 3
