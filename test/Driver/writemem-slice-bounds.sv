// RUN: talos --std=1800-2023 --vpi=off -O1 %s -o %t
// RUN: %t +OUT=%t | FileCheck %s
// RUN: not --status=19 %t +OUT=%t +FINISH 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not --status=19 %t +OUT=%t +SLICE +LOW=6 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not --status=19 %t +OUT=%t +SLICE +LOW=1 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not --status=19 %t +OUT=%t +SLICE +DOWN +LOW=2 2>&1 | FileCheck %s --check-prefix=BAD

// IEEE 1800-2023 21.4–21.5 (LRM 44535–44545, 44791–44794).
// Validate selected memory addresses before writing the file. Read back
// the entire file as text to check order, length and absence of @-words.
module top;
  logic [7:0] ascending [2:6];
  logic [7:0] descending [6:2];
  string path;
  int low, descriptor;

  task automatic expect_contents(string filename, string first,
                                 string second = "");
    int file_handle = $fopen(filename, "r");
    string line;
    if (file_handle == 0 || $fgets(line, file_handle) == 0 || line != first)
      $fatal(1, "wrong first line: %s", line);
    if (second != "" &&
        ($fgets(line, file_handle) == 0 || line != second))
      $fatal(1, "wrong second line: %s", line);
    if ($fgetc(file_handle) != -1)
      $fatal(1, "unexpected trailing data");
    $fclose(file_handle);
  endtask

  initial begin
    if (!$value$plusargs("OUT=%s", path))
      $fatal(1, "missing output path");
    path = {path, ".hex"};
    ascending = '{8'h11, 8'h22, 8'h33, 8'h44, 8'h55};
    descending = '{8'h66, 8'h55, 8'h44, 8'h33, 8'h22};

    if ($test$plusargs("FINISH") || $test$plusargs("SLICE")) begin
      descriptor = $fopen(path, "w");
      $fdisplay(descriptor, "7e");
      $fclose(descriptor);
      if ($test$plusargs("FINISH"))
        $writememh(path, ascending[3:4], 3, 5);
      else begin
        if (!$value$plusargs("LOW=%d", low))
          $fatal(1, "missing slice index");
        if ($test$plusargs("DOWN"))
          $writememh(path, ascending[low -: 2]);
        else
          $writememh(path, ascending[low +: 2]);
      end
      expect_contents(path, "7e\n");
      $display("contents preserved");
      $finish;
    end

    $writememh(path, ascending[3:4]);
    expect_contents(path, "22\n", "33\n");
    $display("ascending contents exact");

    $writememh(path, descending[5:4]);
    expect_contents(path, "44\n", "55\n");
    $display("descending contents exact");

    low = 3;
    $writememh(path, ascending[low -: 2]);
    expect_contents(path, "11\n", "22\n");
    $display("indexed-down contents exact");
    $finish;
  end
endmodule

// CHECK: {{^ascending contents exact$}}
// CHECK-NEXT: {{^descending contents exact$}}
// CHECK-NEXT: {{^indexed-down contents exact$}}
// BAD: ERROR: $writememh: address is outside the selected memory range
// BAD: {{^contents preserved$}}
