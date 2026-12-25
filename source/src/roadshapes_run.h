#pragma once
// Road shapes, game side (roadshapes.cpp): the shipped data file, the meshes through the game's own loader, and the answers.
namespace roadshapes {
void Tick(bool loading);                                              // main thread: loads at most a frame's budget of meshes
bool Height(double x, double y, double zRef, double window, double& z, float* n);  // any thread
bool Settled();                                                        // main thread: nothing left to load here
void Note(double x, double y, double z);                              // any thread: a measured ground hit, for the per-mesh trust
}
