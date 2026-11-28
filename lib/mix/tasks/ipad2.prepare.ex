defmodule Mix.Tasks.Ipad2.Prepare do
  @shortdoc "Prepares the iOS launcher package for a jailbroken iPad2,1"
  @moduledoc """
  Prepares the iOS launcher package, on this computer.

      MIX_TARGET=ipad2_1 mix ipad2.prepare --yes
      MIX_TARGET=ipad2_1 mix ipad2.prepare --ipsw ~/Downloads/iPad2,1_8.4.1_12H321_Restore.ipsw
      MIX_TARGET=ipad2_1 mix ipad2.prepare --from-cascadia ~/src/Project-Cascadia

  Downloads, unless they are already cached or given, Apple's iPad2,1
  iOS 8.4.1 restore image (about 1.4 GB, from Apple) and kloader, checks
  both against pinned hashes, derives Apple's boot files from them and
  assembles the package in `_build/<target>_<env>/ipad2_1/`. `--yes`
  allows the downloads. See the system's README.

  The package contains Apple's code and kloader: do not redistribute it.
  """
  use Mix.Task

  alias NervesSystemIpad21.Script

  @impl Mix.Task
  def run(args) do
    Script.check_target!()
    Script.run!("prepare", ["--out", Script.out_dir()] ++ args)
  end
end
