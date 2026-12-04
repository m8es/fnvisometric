#pragma once
// Fog of war over the Mojave for the travel map (after Jeremy's Immersive Travel): a 20 x 20
// grid over the playable map that clears around the player as they explore, kept in the
// plugin's co-save next to each save game.
struct NVSEInterface;

namespace fnviso::fog
{
    constexpr int kGrid = 20;

    void Install(NVSEInterface* nvse, unsigned pluginHandle);   // co-save callbacks
    void Tick();                                  // main loop: reveal around the player once a second
    void Reveal(float x, float y);                // clear the squares around a Mojave world point
    bool Explored(int col, int row);
    bool Initialized();                           // false until the first map open of a save
    void MarkInitialized();
    // Map fraction (as on the world map texture) of square centre (col, row), and of one square.
    void SquareUV(int col, int row, float& u, float& v);
    float SquareSizeUV();
}
