#include "core/util/Joaat.hpp"
#include "Command.hpp"
#include "BoolCommand.hpp"
#include "Commands.hpp"
#include "game/backend/RemoteControl.hpp"

namespace YimMenu
{
	Command::Command(std::string name, std::string label, std::string description, int num_args) :
	    m_Name(name),
	    m_Label(label),
	    m_Description(description),
	    m_NumArgs(num_args),
	    m_Hash(Joaat(name))
	{
		Commands::AddCommand(this);
	}

	void Command::Call()
	{
		if (dynamic_cast<BoolCommand*>(this) == nullptr && RemoteControl::HandleLocalCommandCall(m_Name))
			return;
		OnCall();
	}

	void Command::MarkDirty()
	{
		Commands::MarkDirty();
	}
}