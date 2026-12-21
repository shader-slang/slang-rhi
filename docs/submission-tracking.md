# Submission tracking

Work submitted to a command queue executes asynchronously. slang-rhi offers two ways to find out
when it has finished:

- Submission IDs track completion of the submissions made to one queue. They are available on all
  backends.
- Fences are synchronization objects that submissions can wait for and signal. They are only
  available on backends with a native fence primitive.

Use submission IDs to track completion of submitted work. Use fences when a submission has to wait
for a value before it executes, or when the synchronization has to be shared with another API
through a shared handle.

For backend support, see the API implementation status of
[`ICommandQueue`](api.md#icommandqueue-interface) and [`IFence`](api.md#ifence-interface).

## Submission IDs

Every successful `ICommandQueue::submit` call is assigned a submission ID, returned through the
optional `outSubmissionID` argument. This includes submissions without command buffers. A failed
`submit` does not write `outSubmissionID`.

Submission IDs are:

- per queue,
- greater than 0,
- strictly increasing, but not necessarily consecutive.

```cpp
uint64_t submissionID = 0;
SLANG_RETURN_ON_FAIL(queue->submit(commandBuffer, &submissionID));

// Poll ...
uint64_t completedID = 0;
SLANG_RETURN_ON_FAIL(queue->getCompletedSubmissionID(&completedID));
bool done = completedID >= submissionID;

// ... or block, with an optional timeout in nanoseconds.
SLANG_RETURN_ON_FAIL(queue->waitForSubmission(submissionID));
```

## Completion

`getCompletedSubmissionID` returns the highest ID for which the submission and all earlier
submissions to the queue have completed. It returns 0 if no submission has completed yet, and the
value never decreases.

Completed means that the submission is no longer executing, not that it succeeded.

Completion is never reported early, but it can be reported late. CUDA, D3D11 and WebGPU have no
per-submission completion signal, so on these backends a submission can be reported as completed
only once later submissions have completed as well.

`waitForSubmission` blocks until the submission with the given ID and all earlier submissions have
completed. The timeout is in nanoseconds and defaults to `kTimeoutInfinite`; a timeout of 0 only
checks for completion.

| Result               | Meaning                                                                               |
|----------------------|---------------------------------------------------------------------------------------|
| `SLANG_OK`           | The submission has completed. An ID of 0 is always complete.                          |
| `SLANG_E_TIME_OUT`   | The submission did not complete within the timeout.                                   |
| `SLANG_E_INVALID_ARG`| The ID is larger than the ID of the last submission.                                  |
| any other failure    | A device error, e.g. the device was lost. Whether the submission has completed is not known. |

`waitOnHost` blocks until all work submitted to the queue has completed, without needing an ID.

## Thread safety

Calls to `submit` must be externally synchronized on all backends.

Thread safety of `getCompletedSubmissionID` and `waitForSubmission` depends on the backend:

| Backend                         | `getCompletedSubmissionID` / `waitForSubmission`                                         |
|---------------------------------|------------------------------------------------------------------------------------------|
| D3D12, Vulkan, Metal, CUDA, CPU | Can be called from any thread, also while another thread calls `submit` or `waitOnHost`. |
| D3D11, WebGPU                   | Must be externally synchronized with all other use of the device and its objects.        |

On D3D11 and WebGPU, completion is detected using the device (the immediate context, the Dawn
device), which is not thread-safe. Querying completion there can issue commands (an event query, a
work-done request) and flush them.

## Execute callbacks

An execute callback (`ICommandEncoder::executeCallback`) can run inside `submit`, depending on the
backend. It must not call `submit` or `waitOnHost`.

## CUDA graph capture

On CUDA, a submission whose commands are captured into a graph (`SubmitDesc::cudaStream` is a
capturing stream) does not execute anything. It is assigned an ID, which orders it with other
submissions, but completion of that ID does not track execution of the graph. Execution of the
graph needs to be synchronized using CUDA.

The queue does not keep the captured command buffers alive either. Keep them, and the resources
they use, alive for as long as the graph can be launched.

## Fences

Fences (`IFence`) are timeline fences: each holds a 64-bit value. A submission can wait for fences
to reach a value before its command buffers execute (`SubmitDesc::waitFences`), and signal fences
after they have executed (`SubmitDesc::signalFences`). `IDevice::waitForFences` waits for fences on
the host.

Fences are only available on backends that have a native primitive for them. Support is reported
by two features:

| Feature                | Meaning                                                                             |
|------------------------|-------------------------------------------------------------------------------------|
| `Feature::Fence`       | Fences are available (D3D12, Vulkan, Metal).                                        |
| `Feature::SharedFence` | Fences can be created with a shared handle (`FenceDesc::isShared`, `IFence::getSharedHandle`). Reported on D3D12, and on Vulkan if timeline semaphores can be exported. |

Without `Feature::Fence`, `createFence` and submissions that wait for or signal fences return
`SLANG_E_NOT_AVAILABLE`.
