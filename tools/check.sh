# all offline checks, groups side by side; run from the project root
mkdir -p build/log
T=build/KeystoneTest_artefacts/Release/KeystoneTest.exe
G="rates latency blocks shift octave clean air extras stress ui"
for g in $G; do $T $g build/shots > build/log/$g.txt 2>&1 & done; wait
for g in $G; do echo "exit $g" > /dev/null; cat build/log/$g.txt; done | grep -v "ALL PASSED"; $T cpu
