$ErrorActionPreference = 'Stop'
code --uninstall-extension local.yiri-local
if ($LASTEXITCODE -ne 0) { throw "code --uninstall-extension failed (exit $LASTEXITCODE)" }
