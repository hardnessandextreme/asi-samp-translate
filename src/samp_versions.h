#pragma once
// Direcciones (RVA dentro de samp.dll) de cada version de SA-MP que soporta el mod.
// R1, R3-1, R5 y DL salen de sampapi (BlastHack). R3 y R4 se ubicaron por firma desde esas, y los de dialogos por firma
// desde R1; todo se verifico
// contra los samp.dll del pack de clientes de open.mp (selftest.exe --samp ruta\samp.dll lo vuelve a revisar).
// 0.3.7-R2 queda fuera: su codigo de red esta ofuscado.
//
// La version se reconoce por el AddressOfEntryPoint del samp.dll. RefChat y RefInput van siempre
// 0x14 y 0x10 bytes antes de RefNetGame.
#include <cstddef>

struct SampVersion {
    const char* name;
    unsigned long entry;
    unsigned long refNetGame;      // CNetGame*
    unsigned long addEntry;        // void CChat::AddEntry(int type, const char* text, const char* prefix, D3DCOLOR, D3DCOLOR)
    unsigned long inputSend;       // void CInput::Send(const char* text): comandos (y en algunas versiones tambien chat)
    unsigned long updateNetwork;   // void CNetGame::UpdateNetwork(): CNetGame::Process lo llama en cada frame
    unsigned long localChat;       // void CLocalPlayer::Chat(const char* text): chat normal
    unsigned long getPlayerPool;   // CPlayerPool* CNetGame::GetPlayerPool()
    unsigned long getLocalPlayer;  // CLocalPlayer* CPlayerPool::GetLocalPlayer()
    unsigned long dialogShow;      // void CDialog::Show(int id, int style, caption, text, button1, button2, BOOL serverside)
    unsigned long dialogClose;     // void CDialog::Close(char button): arma y envia la respuesta
    unsigned long listSelected;    // int CDXUTListBox::GetSelectedIndex(int previous = -1)
    unsigned long listItem;        // DXUTListBoxItem* CDXUTListBox::GetItem(int index): el texto va al principio
};

inline const SampVersion kSampVersions[] = {
    {"0.3.7-R1", 0x31DF13, 0x21A0F8, 0x64010, 0x65C60, 0xAD70, 0x57F0, 0x1160, 0x1A30, 0x6B9C0, 0x6C040, 0x84850, 0x86390},
    {"0.3.7-R3", 0xCC490, 0x26E8DC, 0x67460, 0x69190, 0xAF20, 0x5820, 0x1160, 0x1A30, 0x6F8C0, 0x6FF40, 0x88760, 0x8A2B0},
    {"0.3.7-R3-1", 0xCC4D0, 0x26E8DC, 0x67460, 0x69190, 0xAF20, 0x5820, 0x1160, 0x1A30, 0x6F8C0, 0x6FF40, 0x88760, 0x8A2B0},
    {"0.3.7-R4", 0xCBCB0, 0x26EA0C, 0x67BA0, 0x698C0, 0xB250, 0x5A00, 0x1170, 0x1A40, 0x6FFE0, 0x70660, 0x88EA0, 0x8A9F0},
    {"0.3.7-R5", 0xCBC90, 0x26EB94, 0x67BE0, 0x69900, 0xB260, 0x5A10, 0x1170, 0x1A40, 0x6FFB0, 0x70630, 0x88E70, 0x8A9C0},
    {"0.3.DL-R1", 0xFDB60, 0x2ACA24, 0x67650, 0x69340, 0xAF40, 0x5860, 0x1170, 0x1A80, 0x6FA50, 0x700D0, 0x888F0, 0x8A440},
};

inline const SampVersion* FindSampVersion(unsigned long entry) {
    for (const auto& v : kSampVersions)
        if (v.entry == entry) return &v;
    return nullptr;
}

// Primeros bytes de cada funcion, iguales en todas las versiones. Si no coinciden, no se toca nada.
struct SampPrologue {
    const char* name;
    unsigned long SampVersion::*offset;
    unsigned char bytes[6];
    size_t size;
};

inline const SampPrologue kSampPrologues[] = {
    {"CChat::AddEntry", &SampVersion::addEntry, {0x55, 0x56, 0x8B, 0xE9, 0x57}, 5},
    {"CInput::Send", &SampVersion::inputSend, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}, 6},
    {"CNetGame::UpdateNetwork", &SampVersion::updateNetwork, {0x56, 0x8B, 0xF1, 0x8B}, 4},
    {"CLocalPlayer::Chat", &SampVersion::localChat, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}, 6},
    {"CNetGame::GetPlayerPool", &SampVersion::getPlayerPool, {0x8B, 0x81}, 2},
    {"CPlayerPool::GetLocalPlayer", &SampVersion::getLocalPlayer, {0x8B}, 1},
    {"CDialog::Show", &SampVersion::dialogShow, {0x83, 0xEC, 0x10, 0x53, 0x56, 0x57}, 6},
    {"CDialog::Close", &SampVersion::dialogClose, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8}, 6},
    {"CDXUTListBox::GetSelectedIndex", &SampVersion::listSelected, {0x8B, 0x44, 0x24, 0x04, 0x83, 0xF8}, 6},
    {"CDXUTListBox::GetItem", &SampVersion::listItem, {0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0}, 6},
};

// CDialog, igual en todas (Show y Close coinciden por firma): +0x20 CDXUTListBox*, +0x28 BOOL abierto, +0x30 id.
constexpr unsigned long kDialogList = 0x20, kDialogActive = 0x28, kDialogId = 0x30;

// CInput::Send+14 es "mov eax, [RefNetGame]" en todas: confirma que RefNetGame es el correcto.
constexpr unsigned long kSendRefNetGameAt = 14;
