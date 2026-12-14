#pragma once
#include <functional>

struct Workspace;
int runQuickWorkspace(Workspace &home, std::function<int()> startHost,
                      bool login = false);
int smokeQuickWorkspace();
bool revealQuickWorkspace();
