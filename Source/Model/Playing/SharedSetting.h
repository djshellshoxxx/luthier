#pragma once

namespace luthier
{

/*  A setting that a plug-in parameter and a MIDI controller both move. The parameter is
    pushed again on every block, so its value alone says nothing about who moved last:
    only a different one does. The last of the two to move holds; release() gives the
    setting back to the parameter. Audio thread, or whoever has the engine parked. */
template <typename T>
class SharedSetting
{
public:
    explicit SharedSetting (T initial) noexcept : now (initial), parameter (initial) {}

    void push (T value) noexcept
    {
        if (value == parameter)
            return;

        parameter = value;
        now = value;
    }

    void control (T value) noexcept { now = value; }
    void release() noexcept         { now = parameter; }

    operator T() const noexcept     { return now; }

private:
    T now, parameter;
};

} // namespace luthier
