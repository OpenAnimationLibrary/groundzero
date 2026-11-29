#!/usr/bin/env node
import { serveStdio } from "@modelcontextprotocol/server/stdio";
import { Diagnostics } from "#mcp/diagnostics";
import type { CallRecord } from "#mcp/diagnostics";
import { runDoctor } from "#mcp/doctor";
import { WorkerError } from "#mcp/errors";
import { processEnvironment } from "#mcp/locate";
import { resolveLaunch } from "#mcp/options";
import type { AdapterOptions, DetachedOptions, WorkerOptions } from "#mcp/options";
import type { LogFields } from "#mcp/diagnostic-log";
import { launchLive } from "#mcp/live";
import { releaseReader } from "#mcp/release";
import type { ReleaseReader } from "#mcp/release";
import { createDiscoverServer, createLiveServer, createServer } from "#mcp/server";
import type { NativeApi } from "#mcp/server";
import { guardedStdioTransport } from "#mcp/stdio-guard";
import { launchWorker } from "#mcp/worker";
import type { WorkerConnection } from "#mcp/worker";

/** A worker launched by its first request, so a session that never needs one starts none. */
function deferredWorker(
  options: WorkerOptions,
  releaseCheck: ReleaseReader,
  diagnostics: Diagnostics,
): NativeApi {
  let worker: WorkerConnection | undefined;
  let closed = false;
  return {
    request: (method, params) => {
      if (closed) {
        return Promise.reject(new WorkerError("WORKER_UNAVAILABLE", "MCP connection closed"));
      }
      worker ??= launchWorker(options, diagnostics);
      return worker.request(method, params);
    },
    close: () => {
      closed = true;
      worker?.close();
    },
    loss: () => worker?.loss(),
    releaseCheck,
  };
}

function recordCall(diagnostics: Diagnostics): (record: CallRecord) => void {
  return (record) => diagnostics.call(record);
}

function reportUnavailable(diagnostics: Diagnostics): (error: WorkerError) => void {
  return (error) =>
    diagnostics.report(
      "server.unavailable",
      `Groundzero MCP native worker unavailable: ${error.code}: ${error.message}`,
    );
}

/** A person who starts the server in a terminal sees what it is waiting for and what to run. */
function terminalHint(): void {
  if (!process.stdin.isTTY) return;
  process.stderr.write(
    "GroundZero MCP server: waiting for an MCP client on standard input.\n" +
      `To check the setup and print the lines that add this server to Claude Code and Codex, ` +
      `run: ${process.execPath} ${process.argv[1] ?? "cli.js"} doctor\n`,
  );
}

/** What a session start records: how it is launched, never what it is given. */
function sessionFields(options: AdapterOptions): LogFields {
  const toolsets = options.toolsets.join(",");
  if ("liveSession" in options) {
    return { mode: options.liveSession === undefined ? "live-discover" : "live", toolsets };
  }
  const { grants, domains } = options;
  return { mode: "detached", toolsets, grants: grants.join(","), domains: domains.join(",") };
}

async function main(): Promise<void> {
  const args = process.argv.slice(2);
  if (args[0] === "doctor") {
    process.exitCode = await runDoctor(args.slice(1), (line) => process.stdout.write(`${line}\n`));
    return;
  }
  // The log's folder depends on the workspace, so the launch is read first; a launch that is
  // refused has no workspace, and its failure goes to the per-user log.
  let diagnostics: Diagnostics | undefined;
  try {
    const launch = await resolveLaunch(args);
    diagnostics = Diagnostics.start(processEnvironment(), launch.workspace);
    await serve(launch.options, diagnostics);
  } catch (error) {
    (diagnostics ?? Diagnostics.start()).report(
      "startup.failed",
      `Groundzero MCP startup failed: ${String(error)}`,
    );
    process.exitCode = 1;
  }
}

async function serve(options: AdapterOptions, diagnostics: Diagnostics): Promise<void> {
  diagnostics.learn(options);
  diagnostics.event("session.start", sessionFields(options));
  terminalHint();
  const releaseCheck = releaseReader(processEnvironment().adapterFile, options.executable);
  const workers = new Set<NativeApi>();
  const closeWorkers = () => {
    for (const worker of workers) worker.close();
    workers.clear();
  };
  const handle = serveStdio(
    async () => {
      if ("liveSession" in options && options.liveSession === undefined) {
        const discovered = await createDiscoverServer(
          (instanceId) => launchLive(options, instanceId, diagnostics),
          options.strictResults,
          options.toolsets,
          releaseCheck,
          recordCall(diagnostics),
        );
        return discovered;
      }
      const live =
        "liveSession" in options ? launchLive(options, undefined, diagnostics) : undefined;
      const worker = live ?? deferredWorker(options as DetachedOptions, releaseCheck, diagnostics);
      workers.add(worker);
      const close = () => {
        worker.close();
        workers.delete(worker);
      };
      try {
        const api = {
          request: worker.request.bind(worker),
          close,
          releaseCheck,
          recordCall: recordCall(diagnostics),
          ...("loss" in worker ? { loss: () => worker.loss?.() } : {}),
        };
        if (live) {
          const hello = await live.ready;
          return await createLiveServer(api, hello, options.strictResults, options.toolsets);
        }
        const detached = options as DetachedOptions;
        return createServer(
          api,
          detached.toolsets,
          reportUnavailable(diagnostics),
          options.strictResults,
          detached.domains,
        );
      } catch (error) {
        close();
        throw error;
      }
    },
    { transport: guardedStdioTransport() },
  );
  const stop = () => {
    closeWorkers();
    void handle.close().catch((error: unknown) => {
      diagnostics.report("transport.close_failed", `Cannot close MCP transport: ${String(error)}`);
      process.exitCode = 1;
    });
  };
  process.once("SIGTERM", stop);
  process.once("SIGINT", stop);
  process.once("exit", () => {
    closeWorkers();
    diagnostics.event("session.end");
    diagnostics.log.close();
  });
  process.stdin.once("end", closeWorkers);
}

void main().catch((error: unknown) => {
  process.stderr.write(`Groundzero MCP startup failed: ${String(error)}\n`);
  process.exitCode = 1;
});
