// Works around freezes in Softimage 2015's render core. Its routine that starts the render thread does not look whether one
// is already running, so a second one can appear on the same object. The two then lock each other up while rendering, or
// one takes the other's "quit" signal when the core pauses (as it does when a material is added), and Softimage waits for
// ever. While installed, no second thread is started; as a fallback, a pause that does not end soon sends the signal
// again. Only three of the render core's calls are redirected, in memory, and only in the build whose code matches.
#pragma once

// true once in place. false: the render core is not loaded (yet), or its code is not the expected one (`why`).
bool RenderStallInstall(const char** why = nullptr);
void RenderStallRemove();   // must run before the add-on is unloaded
struct RenderStallCounts {
    int refused = 0;      // second render threads not started
    int stalls = 0;       // pauses that needed the signal again,
    int signals = 0;      //   how often in all,
    double seconds = 0;   //   and how long they took
};
RenderStallCounts RenderStallTake();   // since the last call
