// RUN: talos-opt --convert-talos-sim-to-runtime %s | FileCheck %s

module {
  func.func @io(%ctx: !simulation.context, %fd_bits: i32,
                %value: !simulation.logic<13>, %byte: i32,
                %offset: i64, %origin: i32) -> (i13, i32, i13, i32)
      attributes {simulation.hierarchical_name = "top.io"} {
    %text = simulation.bytes.constant "%m %l value=%0h"
    %path = simulation.bytes.constant "input.bin"
    %mode = simulation.bytes.constant "rb"
    %time_input = arith.constant 1.25 : f64
    %scaled_time = simulation.time.scan_scale %ctx, %time_input
        time_multiplier = 1000 time_precision = -12
    simulation.display %ctx to %fd_bits(%text, %value) newline = true
        radix = <hex> flags = [0, 2, 1]
        <{library_cell = "work.io", scope = "top.io.named",
         time_multiplier = 1000 : i64}>
        : !simulation.bytes, !simulation.logic<13>
        loc("source.sv":12:7)
    %formatted = simulation.string.output_format %ctx(%text, %value)
        radix = <octal> flags = [0, 1]
        <{library_cell = "work.io", scope = "top.io.named",
         time_multiplier = 1000 : i64}> : !simulation.bytes,
        !simulation.logic<13>
    %designated = simulation.string.output_format %ctx(%text, %value)
        radix = <octal> flags = [32, 1]
        <{library_cell = "work.io", scope = "top.io.named",
         time_multiplier = 1000 : i64}> : !simulation.bytes,
        !simulation.logic<13>
    %mcd = simulation.file.open_mcd %ctx, %text :
        (!simulation.context, !simulation.bytes) -> i32
    %file = simulation.file.open %ctx, %path, %mode :
        (!simulation.context, !simulation.bytes, !simulation.bytes) -> i32
    simulation.file.close %ctx, %fd_bits :
        (!simulation.context, i32) -> ()
    simulation.file.flush %ctx, %fd_bits :
        (!simulation.context, i32) -> ()
    %getc = simulation.file.getc %ctx, %fd_bits :
        (!simulation.context, i32) -> i32
    %ungetc = simulation.file.ungetc %ctx, %byte, %fd_bits :
        (!simulation.context, i32, i32) -> i32
    %line, %line_count = simulation.file.getline %ctx, %fd_bits :
        (!simulation.context, i32) -> (i13, i32)
    %data, %read_count = simulation.file.read_packed %ctx, %fd_bits :
        (!simulation.context, i32) -> (i13, i32)
    %token_data, %token_kind, %token_address =
        simulation.file.readmem_token %ctx, %fd_bits <{radix = #simulation.radix<hex>}> :
        (!simulation.context, i32) -> (!simulation.logic<13>, i32, i64)
    %eof = simulation.file.eof %ctx, %fd_bits :
        (!simulation.context, i32) -> i32
    %seek = simulation.file.seek %ctx, %fd_bits, %offset, %origin :
        (!simulation.context, i32, i64, i32) -> i32
    %tell = simulation.file.tell %ctx, %fd_bits :
        (!simulation.context, i32) -> i64
    %rewind = simulation.file.rewind %ctx, %fd_bits :
        (!simulation.context, i32) -> i32
    %verbosity = arith.constant 1 : i32
    simulation.finish %ctx, %verbosity
    simulation.stop %ctx, %verbosity
    simulation.fatal %ctx, %verbosity
    simulation.error %ctx
    simulation.program.exit %ctx
    simulation.publication.batch_begin %ctx
    simulation.publication.batch_end %ctx
    %termination_requested = simulation.termination.requested %ctx
    return %line, %line_count, %data, %read_count : i13, i32, i13, i32
  }

  func.func @aggregate_io(
      %ctx: !simulation.context, %fd_bits: i32,
      %value: !simulation.packed_array<79 : 0 x !simulation.logic<1>>)
      -> !simulation.packed_array<79 : 0 x !simulation.logic<1>> {
    %format = simulation.bytes.constant "%0h"
    %flat = simulation.packed.flatten %value :
        (!simulation.packed_array<79 : 0 x !simulation.logic<1>>) ->
        !simulation.logic<80>
    simulation.display %ctx to %fd_bits(%format, %flat) newline = true
        radix = <hex> flags = [0, 0] : !simulation.bytes,
        !simulation.logic<80>
    %data, %count = simulation.file.read_packed %ctx, %fd_bits :
        (!simulation.context, i32) -> (i80, i32)
    %logic = simulation.logic.from_bits %data :
        i80 -> !simulation.logic<80>
    %result = simulation.packed.unflatten %logic :
        (!simulation.logic<80>) ->
        !simulation.packed_array<79 : 0 x !simulation.logic<1>>
    return %result :
        !simulation.packed_array<79 : 0 x !simulation.logic<1>>
  }

  func.func @virtual_interface_io(
      %ctx: !simulation.context,
      %vif: !simulation.virtual_interface<"@bus", "">) {
    %fd = arith.constant 1 : i32
    simulation.display %ctx to %fd(%vif) newline = false radix = <decimal>
        flags = [256] : !simulation.virtual_interface<"@bus", "">
    return
  }
}

// CHECK-LABEL: func.func @io(
// CHECK: %[[TEXT:.*]] = runtime.bytes.constant "%m %l value=%0h"
// CHECK: %[[PATH:.*]] = runtime.bytes.constant "input.bin"
// CHECK: %[[MODE:.*]] = runtime.bytes.constant "rb"
// CHECK: %[[TIME_INPUT:.*]] = arith.constant 1.250000e+00 : f64
// CHECK: %[[TIME_MULTIPLIER:.*]] = arith.constant 1000 : i64
// CHECK: %[[TIME_PRECISION:.*]] = arith.constant -12 : i32
// CHECK: runtime.time.scan_scale {{.*}}, %[[TIME_INPUT]], %[[TIME_MULTIPLIER]], %[[TIME_PRECISION]]
// CHECK: simulation.context.runtime
// CHECK: runtime.file_descriptor.from_bits
// CHECK: runtime.argument.bytes %[[TEXT]] <{is_format_string = true}>
// CHECK: runtime.argument.empty
// CHECK: runtime.argument.packed %{{.*}}, %{{.*}} <{is_signed = true}>
// CHECK: runtime.argument.array
// CHECK: runtime.format.environment <{library_cell = "work.io", scope = "top.io.named", time_multiplier = 1000 : i64}>
// CHECK: runtime.display
// CHECK: simulation.status.check
// CHECK: runtime.argument.bytes %[[TEXT]] <{is_format_string = true}>
// CHECK: runtime.argument.packed %{{.*}}, %{{.*}} <{is_signed = true}>
// CHECK: runtime.format.environment <{library_cell = "work.io", scope = "top.io.named", time_multiplier = 1000 : i64}>
// CHECK: %[[FORMAT_STATUS:.*]], %[[FORMATTED:.*]] = runtime.string_output_format
// CHECK-NEXT: simulation.status.check %[[FORMAT_STATUS]]
// CHECK: runtime.argument.bytes %[[TEXT]] {{.*}}designated_format = true
// CHECK: %[[DESIGNATED_STATUS:.*]], %[[DESIGNATED:.*]] = runtime.string_output_format
// CHECK-NEXT: simulation.status.check %[[DESIGNATED_STATUS]]
// CHECK: %[[MCD_STATUS:.*]], %[[MCD_FD:.*]] = runtime.file.open_mcd
// CHECK: %[[MCD_BITS:.*]] = runtime.file_descriptor.to_bits %[[MCD_FD]]
// CHECK: %[[OPEN_ZERO:.*]] = arith.constant 0 : i32
// CHECK: %[[MCD_OK:.*]] = runtime.status.is %[[MCD_STATUS]], <ok>
// CHECK: arith.select %[[MCD_OK]], %[[MCD_BITS]], %[[OPEN_ZERO]] : i32
// CHECK: %[[OPEN_STATUS:.*]], %[[OPEN_FD:.*]] = runtime.file.open {{.*}}, %[[PATH]], %[[MODE]]
// CHECK: %[[OPEN_BITS:.*]] = runtime.file_descriptor.to_bits %[[OPEN_FD]]
// CHECK: %[[OPEN_FAILURE:.*]] = arith.constant 0 : i32
// CHECK: %[[OPEN_OK:.*]] = runtime.status.is %[[OPEN_STATUS]], <ok>
// CHECK: arith.select %[[OPEN_OK]], %[[OPEN_BITS]], %[[OPEN_FAILURE]] : i32
// CHECK: %[[CLOSE_STATUS:.*]] = runtime.file.close
// CHECK: %[[FLUSH_STATUS:.*]] = runtime.file.flush
// CHECK: %[[GETC_STATUS:.*]], %[[BYTE:.*]] = runtime.file.getc
// CHECK: %[[BYTE_I32:.*]] = arith.extui %[[BYTE]] : i8 to i32
// CHECK: %[[GETC_FAILURE:.*]] = arith.constant -1 : i32
// CHECK: %[[GETC_OK:.*]] = runtime.status.is %[[GETC_STATUS]], <ok>
// CHECK: arith.select %[[GETC_OK]], %[[BYTE_I32]], %[[GETC_FAILURE]] : i32
// CHECK: %[[UNGETC_STATUS:.*]] = runtime.file.ungetc
// CHECK: %[[UNGETC_SUCCESS:.*]] = arith.constant 0 : i32
// CHECK: %[[UNGETC_FAILURE:.*]] = arith.constant -1 : i32
// CHECK: %[[UNGETC_OK:.*]] = runtime.status.is %[[UNGETC_STATUS]], <ok>
// CHECK: arith.select %[[UNGETC_OK]], %[[UNGETC_SUCCESS]], %[[UNGETC_FAILURE]] : i32
// CHECK: %[[LINE_LIMIT:.*]] = arith.constant 1 : i64
// CHECK: %[[LINE_STATUS:.*]], %[[LINE:.*]] = runtime.file.getline {{.*}}, %[[LINE_LIMIT]]
// CHECK: %[[LINE_SIZE:.*]] = runtime.bytes.size %[[LINE]]
// CHECK: runtime.bytes.to_packed {{.*}} <{high_alignment = false}>
// CHECK: runtime.buffer.release %[[LINE]]
// CHECK: %[[LINE_COUNT:.*]] = arith.trunci %[[LINE_SIZE]] : i64 to i32
// CHECK: %[[LINE_FAILURE:.*]] = arith.constant 0 : i32
// CHECK: %[[LINE_OK:.*]] = runtime.status.is %[[LINE_STATUS]], <ok>
// CHECK: arith.select %[[LINE_OK]], %[[LINE_COUNT]], %[[LINE_FAILURE]] : i32
// CHECK: runtime.bytes.scratch 2
// CHECK: %[[READ_STATUS:.*]], %[[READ_COUNT:.*]] = runtime.file.read
// CHECK: runtime.bytes.to_packed {{.*}} <{high_alignment = true}>
// CHECK: %[[READ_COUNT_I32:.*]] = arith.trunci %[[READ_COUNT]] : i64 to i32
// CHECK: %[[READ_FAILURE:.*]] = arith.constant 0 : i32
// CHECK: %[[READ_OK:.*]] = runtime.status.is %[[READ_STATUS]], <ok>
// CHECK: arith.select %[[READ_OK]], %[[READ_COUNT_I32]], %[[READ_FAILURE]] : i32
// CHECK: %[[TOKEN_VALUE_SCRATCH:.*]] = runtime.bytes.scratch 2
// CHECK: %[[TOKEN_UNKNOWN_SCRATCH:.*]] = runtime.bytes.scratch 2
// CHECK: %[[TOKEN_STATUS:.*]], %[[TOKEN_KIND:.*]], %[[TOKEN_ADDRESS:.*]] = runtime.file.readmem_token
// CHECK-NEXT: simulation.status.check %[[TOKEN_STATUS]]
// CHECK: runtime.bytes.to_packed %[[TOKEN_VALUE_SCRATCH]]
// CHECK: runtime.bytes.to_packed %[[TOKEN_UNKNOWN_SCRATCH]]
// A descriptor that is not open can never deliver a byte, so IEEE 1800-2017
// 21.3.6's "non-zero when EOF has been detected" is the honest answer for one:
// $feof reports end of file rather than the zero that means more is coming.
// CHECK: %[[EOF_STATUS:.*]], %[[EOF_VALUE:.*]] = runtime.file.eof
// CHECK: %[[EOF_FAILURE:.*]] = arith.constant 1 : i32
// CHECK: %[[EOF_OK:.*]] = runtime.status.is %[[EOF_STATUS]], <ok>
// CHECK: arith.select %[[EOF_OK]], %[[EOF_VALUE]], %[[EOF_FAILURE]] : i32
// CHECK: %[[SEEK_STATUS:.*]] = runtime.file.seek
// CHECK: %[[SEEK_SUCCESS:.*]] = arith.constant 0 : i32
// CHECK: %[[SEEK_FAILURE:.*]] = arith.constant -1 : i32
// CHECK: %[[SEEK_OK:.*]] = runtime.status.is %[[SEEK_STATUS]], <ok>
// CHECK: arith.select %[[SEEK_OK]], %[[SEEK_SUCCESS]], %[[SEEK_FAILURE]] : i32
// CHECK: %[[TELL_STATUS:.*]], %[[OFFSET:.*]] = runtime.file.tell
// CHECK: %[[TELL_FAILURE:.*]] = arith.constant -1 : i64
// CHECK: %[[TELL_OK:.*]] = runtime.status.is %[[TELL_STATUS]], <ok>
// CHECK: arith.select %[[TELL_OK]], %[[OFFSET]], %[[TELL_FAILURE]] : i64
// CHECK: %[[REWIND_STATUS:.*]] = runtime.file.rewind
// CHECK: %[[REWIND_SUCCESS:.*]] = arith.constant 0 : i32
// CHECK: %[[REWIND_FAILURE:.*]] = arith.constant -1 : i32
// CHECK: %[[REWIND_OK:.*]] = runtime.status.is %[[REWIND_STATUS]], <ok>
// CHECK: arith.select %[[REWIND_OK]], %[[REWIND_SUCCESS]], %[[REWIND_FAILURE]] : i32
// CHECK: %[[FINISH_STATUS:.*]] = runtime.finish
// CHECK-NEXT: simulation.status.check %[[FINISH_STATUS]]
// CHECK: %[[STOP_STATUS:.*]] = runtime.stop
// CHECK-NEXT: simulation.status.check %[[STOP_STATUS]]
// CHECK: %[[FATAL_STATUS:.*]] = runtime.fatal
// CHECK-NEXT: simulation.status.check %[[FATAL_STATUS]]
// CHECK: %[[ERROR_STATUS:.*]] = runtime.error
// CHECK-NEXT: simulation.status.check %[[ERROR_STATUS]]{{$}}
// IEEE 1800-2023 24.7: $exit also kills the thread that runs it, whose status
// then ends it without a failure, as a kill of itself does (9.7).
// CHECK: %[[EXIT_STATUS:.*]] = runtime.program.exit
// CHECK-NEXT: simulation.status.check %[[EXIT_STATUS]] caller_kill
// CHECK: %[[BATCH_BEGIN_STATUS:.*]] = runtime.publication.batch_begin
// CHECK-NEXT: simulation.status.check %[[BATCH_BEGIN_STATUS]]
// CHECK: %[[BATCH_END_STATUS:.*]] = runtime.publication.batch_end
// CHECK-NEXT: simulation.status.check %[[BATCH_END_STATUS]]
// CHECK: %[[TERMINATION_REQUESTED:.*]] = runtime.termination.requested

// CHECK-LABEL: func.func @aggregate_io(
// CHECK-SAME: %{{.*}}: i80, %{{.*}}: i80) -> (i80, i80)
// CHECK: runtime.argument.packed {{.*}}, {{.*}} <{is_signed = false}>
// CHECK: runtime.display
// CHECK: runtime.file.read
// CHECK-NOT: simulation.packed.

// CHECK-LABEL: func.func @virtual_interface_io(
// CHECK: %[[VIF_ID:.*]] = simulation.virtual_interface.scope %{{.*}}
// CHECK: runtime.argument.virtual_interface %[[VIF_ID]]
// CHECK: runtime.display
