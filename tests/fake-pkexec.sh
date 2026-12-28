#!/bin/bash
# Takes the place of pkexec and isolx-helper in test_gui: keeps the job, and acts as $FAKE_DIR/mode
# says. No drive is touched.
read -r job
printf '%s\n' "$job" > "$FAKE_DIR/job.json"
image=$(printf '%s' "$job" | sed -n 's/.*"imagePath":"\([^"]*\)".*/\1/p')
out() { printf '%s\n' "$1"; }
case "$(cat "$FAKE_DIR/mode")" in
dismissed) exit 126 ;;
crash) kill -9 $$ ;;
fail) out '{"t":"done","ok":false,"error":"Write error at offset 42: Input/output error"}'; exit 1 ;;
savefail) echo partial > "$image"; out '{"t":"done","ok":false,"error":"Read error"}'; exit 1 ;;
saveok) echo NEWIMAGE > "$image"; out '{"t":"done","ok":true}' ;;
slow)
	out '{"t":"progress","op":"writeimage","pct":40,"msg":"Writing image","done":"400","total":"1000"}'
	read -r _
	out '{"t":"done","ok":false,"error":"Cancelled"}'
	exit 1 ;;
ok)
	for step in "analyze 0" "zero 0" "partition 0" "format 100" "filecopy 50" "filecopy 100" "fixmbr 50" "patch 10" \
	            "finalize 0" "finalize 50" "verify 50" "verify 100" "finalize 100"; do
		set -- $step
		out "{\"t\":\"progress\",\"op\":\"$1\",\"pct\":$2,\"msg\":\"$1\"}"
		sleep 0.02
	done
	out '{"t":"done","ok":true}' ;;
esac
