# The dashboard's build checks the TypeScript types, then builds all three pages with Vite.
scfa_check_needs(PROGRAMS npm)
scfa_check_step(npm --prefix tools/dashboard ci --ignore-scripts --no-audit --no-fund)
scfa_check_run(npm --prefix tools/dashboard run build)
