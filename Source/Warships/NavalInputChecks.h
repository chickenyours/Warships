#pragma once

class UWorld;

// Opt-in runtime check for -NavalInputTest. Call once after Super::StartPlay().
// Runs real PlayerController InputKey events and exits the process with status 0/1.
void StartNavalInputChecks(UWorld* World);
