//! kiln: creates, builds, runs, tests and inspects kiln apps.
mod addresses;
mod build;
mod cache;
mod cmake;
mod compile;
mod create;
mod dev;
mod device;
mod devtools;
mod doctor;
mod editor;
mod env;
mod hot;
mod java;
mod inspect;
mod live;
mod pack;
mod probe;
mod project;
mod ready;
mod run;
mod shrink;
mod template;
mod ui;

use std::path::PathBuf;

use anyhow::{Result, bail};
use clap::{Args, Parser, Subcommand};
use serde_json::json;

use cmake::Abi;
use pack::{Package, Signing};
use project::Project;

/// Builds native Android and desktop apps with kiln.
#[derive(Parser)]
#[command(name = "kiln", disable_version_flag = true, arg_required_else_help = true)]
struct Cli {
    /// Print JSON, one value a line
    #[arg(long, global = true)]
    json: bool,
    /// Print each command that runs and all of its output
    #[arg(short, long, global = true)]
    verbose: bool,
    #[command(subcommand)]
    command: Commands,
}

#[derive(Subcommand)]
enum Commands {
    /// Create an app
    Create(create::Create),
    /// Build, install and start an app, and show its log
    Run(run::Run),
    /// Build an app to install or publish
    #[command(subcommand)]
    Build(Build),
    /// Run an app's tests (kiln's own, in kiln's folder)
    Test(run::Test),
    /// List the devices an app can run on
    Devices,
    /// Show the log of an app that is running
    Logs {
        app: Option<String>,
        #[arg(short, long, value_name = "ID")]
        device: Option<String>,
    },
    /// Open the tools for a running app: its parts, its frames and its log
    Devtools {
        app: Option<String>,
        #[arg(short, long, value_name = "ID")]
        device: Option<String>,
    },
    /// Show what is on a running app's screen, and the code each part comes from
    Inspect {
        app: Option<String>,
        #[arg(short, long, value_name = "ID")]
        device: Option<String>,
        /// The parts inside kiln's own components too
        #[arg(long)]
        all: bool,
    },
    /// Install Kiln's extension in VS Code
    Vscode {
        /// The editor's command: code, codium, cursor...
        editor: Option<String>,
    },
    /// Check that everything kiln needs is installed
    Doctor,
    /// Delete what was built for an app
    Clean {
        app: Option<String>,
        /// Delete every build of kiln and its samples too
        #[arg(long)]
        all: bool,
    },
    /// List kiln's samples
    Samples,
    /// Pack a library you built yourself (in C, or with another build system) into an APK
    Pack {
        /// The folder with the app's kiln.toml
        app: Option<String>,
        /// A library for each ABI
        #[arg(long = "lib", value_name = "ABI=FILE", required = true)]
        libs: Vec<String>,
        #[arg(long)]
        debug: bool,
        #[command(flatten)]
        signing: Signing,
        #[arg(long, value_name = "FILE")]
        out: Option<PathBuf>,
    },
    /// Move kiln to its newest version
    Upgrade { version: Option<String> },
    #[command(hide = true)]
    Compile {
        #[arg(trailing_var_arg = true, allow_hyphen_values = true)]
        words: Vec<String>,
    },
    /// Show kiln's version
    Version,
    /// Work on kiln itself
    #[command(subcommand)]
    Dev(dev::Dev),
}

#[derive(Args)]
struct Common {
    /// An app's folder, or one of kiln's samples [default: the app this folder is in]
    app: Option<String>,
    /// The ABIs to build [default: both]
    #[arg(long, value_delimiter = ',')]
    abi: Vec<Abi>,
    /// Debuggable, and answering kiln's tools
    #[arg(long)]
    debug: bool,
    /// Link-time optimization: a slightly smaller library and a slower build
    #[arg(long)]
    lto: bool,
}

#[derive(Subcommand)]
enum Build {
    /// An APK
    Apk {
        #[command(flatten)]
        common: Common,
        #[command(flatten)]
        signing: Signing,
        /// Where to write it
        #[arg(long, value_name = "FILE")]
        out: Option<PathBuf>,
    },
    /// An Android App Bundle for Google Play
    Bundle {
        #[command(flatten)]
        common: Common,
        #[command(flatten)]
        signing: Signing,
        #[arg(long, value_name = "FILE")]
        out: Option<PathBuf>,
    },
    /// The app's native library
    Lib {
        #[command(flatten)]
        common: Common,
    },
    /// The app's program for this computer
    Desktop { app: Option<String> },
}

impl Common {
    fn open(&self) -> Result<Project> {
        Project::find(self.app.as_deref())
    }
    fn abis(&self) -> Vec<Abi> {
        if self.abi.is_empty() { Abi::ALL.to_vec() } else { self.abi.clone() }
    }
    fn options(&self, signing: Signing) -> build::Options {
        build::Options { debug: self.debug, lto: self.lto, signing }
    }
}

impl Build {
    fn run(self) -> Result<()> {
        match self {
            Build::Apk { common, signing, out } => build::built(&build::apk(&common.open()?, &common.options(signing), &common.abis(), out.as_deref())?),
            Build::Bundle { common, signing, out } => {
                if common.debug {
                    bail!("Play takes release bundles only: leave --debug out");
                }
                build::built(&build::bundle(&common.open()?, &common.options(signing), &common.abis(), out.as_deref())?)
            }
            Build::Lib { common } => build::libraries(&common.open()?, &common.options(Signing::default()), &common.abis())?.iter().try_for_each(|(_, f)| build::built(f)),
            Build::Desktop { app } => build::built(&build::desktop(&Project::find(app.as_deref())?, false)?),
        }
    }
}

fn clean(app: Option<&str>, all: bool) -> Result<()> {
    let root = env::root();
    let mut gone: Vec<PathBuf> = Vec::new();
    if all {
        gone.extend(["android", "android-lto", "host", "asan", "pack", "apk", "java", "aar", "kiln.aar"].map(|d| root.join("build").join(d)));
    }
    if !all || app.is_some() {
        let app = Project::find(app)?;
        gone.push(root.join("build/pack").join(&app.app.package));
        for tree in ["host", "android/arm64-v8a", "android/x86_64", "android-lto/arm64-v8a", "android-lto/x86_64"] {
            let tree = root.join("build").join(tree);
            gone.push(tree.join("app").join(&app.app.name));
            gone.push(tree.join("samples").join(&app.app.name));
        }
        if app.is_sample() {
            gone.extend(["apk", "aab"].map(|e| app.output(e)));
        } else {
            gone.push(app.dir.join("build"));
        }
    }
    gone.retain(|p| p.exists());
    for path in &gone {
        if path.is_dir() { std::fs::remove_dir_all(path)? } else { std::fs::remove_file(path)? }
    }
    // A tree with folders missing is configured again.
    for tree in ["host", "android/arm64-v8a", "android/x86_64", "android-lto/arm64-v8a", "android-lto/x86_64"] {
        let _ = std::fs::remove_file(root.join("build").join(tree).join("kiln.args"));
    }
    ui::result(json!({ "removed": gone }), if gone.is_empty() { "Nothing to delete.".into() } else { gone.iter().map(|p| format!("Deleted {}", p.display())).collect::<Vec<_>>().join("\n") });
    Ok(())
}

fn pack(app: Option<&str>, libs: &[String], debug: bool, signing: Signing, out: Option<PathBuf>) -> Result<()> {
    let app = Project::find(app)?;
    let libraries = libs.iter().map(|spec| {
        let Some((abi, file)) = spec.split_once('=').and_then(|(a, f)| Some((Abi::parse(a)?, PathBuf::from(f)))) else {
            bail!("--lib takes arm64-v8a=file.so or x86_64=file.so, not {spec}");
        };
        Ok((abi, file))
    }).collect::<Result<_>>()?;
    let out = out.unwrap_or_else(|| app.output("apk"));
    Package { project: &app, libraries, debug, signing }.apk(&out)?;
    build::built(&out)
}

fn run(command: Commands) -> Result<bool> {
    match command {
        Commands::Create(c) => c.run()?,
        Commands::Run(r) => r.run()?,
        Commands::Build(b) => b.run()?,
        Commands::Test(t) => return t.run(),
        Commands::Devices => device::list()?,
        Commands::Logs { app, device } => run::logs(&Project::find(app.as_deref())?, &device::choose_device(device.as_deref())?)?,
        Commands::Vscode { editor } => editor::install(editor.as_deref())?,
        Commands::Devtools { app, device } => devtools::run(app.as_deref(), device.as_deref())?,
        Commands::Inspect { app, device, all } => inspect::run(app.as_deref(), device.as_deref(), all)?,
        Commands::Doctor => return doctor::run(),
        Commands::Clean { app, all } => clean(app.as_deref(), all)?,
        Commands::Samples => {
            let all = project::samples();
            let rows: Vec<_> = all.iter().map(|p| json!({ "name": p.app.name, "package": p.app.package, "dir": p.dir })).collect();
            ui::result(json!({ "samples": rows }), all.iter().map(|p| format!("{:12} {}", p.app.name, p.app.package)).collect::<Vec<_>>().join("\n"));
        }
        Commands::Pack { app, libs, debug, signing, out } => pack(app.as_deref(), &libs, debug, signing, out)?,
        Commands::Upgrade { version } => dev::upgrade(version.as_deref())?,
        Commands::Compile { words } => std::process::exit(compile::run(&words)?),
        Commands::Version => dev::show_version()?,
        Commands::Dev(d) => d.run()?,
    }
    Ok(true)
}

fn main() {
    let cli = Cli::parse();
    ui::setup(cli.json, cli.verbose);
    match run(cli.command) {
        Ok(true) => {}
        Ok(false) => std::process::exit(1),
        Err(error) => {
            let text = format!("{error:#}");
            if ui::json() { ui::event(json!({ "event": "error", "text": text })) } else { eprintln!("kiln: {text}") }
            std::process::exit(1);
        }
    }
}
