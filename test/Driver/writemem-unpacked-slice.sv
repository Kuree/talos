// RUN: talos --std=1800-2023 --vpi=off -O1 %s -o %t
// RUN: %t +OUT=%t | FileCheck %s --implicit-check-not=WARNING
// RUN: not --status=19 %t +OUT=%t +BAD 2>&1 | FileCheck %s --check-prefix=BAD

// IEEE 1800-2023 21.4–21.5 (LRM 44535–44545, 44590–44599, 44664–44671,
// 44755–44763, 44791–44794). Address arguments name indices within the
// selected range. Without arguments the file follows numeric address order.
module top;
  logic [7:0] ascending [2:6];
  logic [7:0] descending [6:2];
  logic [7:0] signed_indices [-3:1];
  logic [7:0] matrix [0:1][2:6];
  logic [7:0] loaded [0:1];
  logic [7:0] preserved [0:0];
  string base, path;
  int descriptor, evaluations;
  int negative_base = -2;

  function automatic int first_index();
    ++evaluations;
    return 4;
  endfunction

  initial begin
    if (!$value$plusargs("OUT=%s", base))
      $fatal(1, "missing output path");
    ascending = '{8'h11, 8'h22, 8'h33, 8'h44, 8'h55};
    descending = '{8'h66, 8'h55, 8'h44, 8'h33, 8'h22};
    signed_indices = '{8'ha0, 8'ha1, 8'ha2, 8'ha3, 8'ha4};
    matrix[1] = '{8'h11, 8'h22, 8'h3x, 8'h44, 8'h55};

    if ($test$plusargs("BAD")) begin
      path = {base, ".bad"};
      descriptor = $fopen(path, "w");
      $fdisplay(descriptor, "7e");
      $fclose(descriptor);
      $writememh(path, ascending[3:4], 2, 3);
      $readmemh(path, preserved);
      $display("preserved=%h", preserved[0]);
      $finish;
    end

    path = {base, ".hex"};
    $writememh(path, ascending[3:4]);
    $readmemh(path, loaded);
    $display("ascending=%h,%h", loaded[0], loaded[1]);

    $writememh(path, descending[5:4]);
    $readmemh(path, loaded);
    $display("descending=%h,%h", loaded[0], loaded[1]);

    $writememh(path, descending[5 -: 2], 5, 4);
    $readmemh(path, loaded);
    $display("explicit=%h,%h", loaded[0], loaded[1]);

    $writememh(path, signed_indices[negative_base +: 2]);
    $readmemh(path, loaded);
    $display("negative=%h,%h", loaded[0], loaded[1]);

    $writememh(path, ascending, 3, 4);
    $readmemh(path, loaded);
    $display("whole-control=%h,%h", loaded[0], loaded[1]);

    path = {base, ".bin"};
    $writememb(path, matrix[1][first_index() +: 2], 5, 4);
    $readmemb(path, loaded);
    $display("indexed=%h,%h evaluations=%0d", loaded[0], loaded[1],
             evaluations);
    $finish;
  end
endmodule

// CHECK: ascending=22,33
// CHECK-NEXT: descending=44,55
// CHECK-NEXT: explicit=55,44
// CHECK-NEXT: negative=a1,a2
// CHECK-NEXT: whole-control=22,33
// CHECK-NEXT: indexed=44,3x evaluations=1
// BAD: ERROR: $writememh: address is outside the selected memory range
// BAD: preserved=7e
