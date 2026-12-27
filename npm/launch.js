#!/usr/bin/env node
import { spawn } from 'node:child_process'
import { fileURLToPath } from 'node:url'

let target = process.platform === 'darwin' ? 'darwin' : `linux-${process.arch}`
let binary = fileURLToPath(new URL(`bin/${target}/txt`, import.meta.url))
let server = spawn(binary, process.argv.slice(2), { stdio: 'inherit' })

for (let signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) {
  process.on(signal, () => server.kill(signal))
}

// Ends by the signal that ended the server, or with 1 for one Node ignores, such as SIGPIPE.
server.on('exit', (code, signal) => {
  if (!signal) return process.exit(code)

  process.exitCode = 1
  process.removeAllListeners(signal)
  process.kill(process.pid, signal)
})
