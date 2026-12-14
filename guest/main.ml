let () =
  try Prog.serve () with Failure reason ->
    Printf.printf "DB-ERROR %S\n%!" reason; exit 1
