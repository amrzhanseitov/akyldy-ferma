# Terraform for the farm Worker

This folder describes the server part of Akyldy Ferma: the Cloudflare Worker that runs the Telegram bot @Robo_Ferma_bot, takes readings from the laptop and calls Llama 4 Scout on Workers AI. Terraform 1.6 or newer, Cloudflare provider 5.29.

## What it creates

- `cloudflare_workers_script`: the Worker code from `worker/src/index.js`, its secrets and variables, Workers Logs turned on.
- `cloudflare_workers_script_subdomain`: the public `workers.dev` URL.
- Workers AI binding, if `ai_binding` is set. The Worker uses Llama 4 Scout 17B and Llama 3.2 11B Vision as a fallback.
- Durable Object binding with SQLite storage for the PIN, linked chats, command queue and last readings, if `durable_object` is set. On the first deploy a migration creates the class.
- `cloudflare_workers_cron_trigger`: the daily report, if `report_cron` is set. 9:00 in Almaty is `0 4 * * *` in UTC.

## Layout

```
terraform/
├── versions.tf          Terraform and provider versions, provider config
├── main.tf              workspace guard and the module call
├── variables.tf         inputs of the root
├── outputs.tf           Worker name and URL
├── envs/
│   ├── dev.tfvars.example
│   └── prod.tfvars.example
└── modules/farm_worker/
    ├── main.tf          script, subdomain, AI, Durable Object, cron
    ├── variables.tf
    ├── outputs.tf
    └── versions.tf
```

## Module farm_worker

| Input | Meaning |
|---|---|
| `account_id` | Cloudflare account |
| `script_name` | Worker name |
| `workers_subdomain` | account subdomain on workers.dev, only for the URL output |
| `script_file`, `main_module` | Worker code and its main module name |
| `secrets` | secret bindings, sensitive |
| `vars` | plain text bindings |
| `ai_binding` | name of the Workers AI binding, null turns it off |
| `durable_object` | binding, class name and `migrate` flag of the Durable Object, null turns it off |
| `report_cron` | cron in UTC, null turns it off |

| Output | Meaning |
|---|---|
| `script_name` | deployed Worker name |
| `url` | public URL, goes into `FERMA_CLOUD` on the laptop |

## Environments and state

There are two workspaces, `dev` and `prod`. Each has its own state in `terraform.tfstate.d/<env>/`, which is kept locally and never committed: `.gitignore` excludes `*.tfstate` and `.terraform/`. The dev Worker is called `minifarm-dev`, the prod one `minifarm`. A guard in `main.tf` stops the run if `env` in the tfvars file does not match the selected workspace.

Secrets live only in `envs/dev.tfvars` and `envs/prod.tfvars`. Those files are ignored by git, only the `.example` files are committed.

## Run from an empty account

1. Create an API token in the Cloudflare dashboard with the Workers Scripts Edit permission.
2. The Worker code is already in `worker/src/index.js`.
3. Copy `envs/dev.tfvars.example` to `envs/dev.tfvars` and fill it in: `TG_TOKEN`, `DEVICE_KEY`, `ADMIN_KEY` and optionally `GEMINI_KEY`. The AI binding is `AI`, the Durable Object binding is `HUB` with class `Hub`.
4. Run:

```bash
export TF_VAR_cloudflare_api_token=...
terraform init
terraform workspace new dev
terraform plan -var-file=envs/dev.tfvars -out=dev.plan
terraform apply dev.plan
```

5. Open `<worker_url>/setup?key=<ADMIN_KEY>` once. The Worker sets the Telegram webhook with a secret token and the bot commands itself.

## Take over the running prod Worker

The prod Worker already exists, so it has to be imported before the first apply, otherwise Terraform would try to create it again.

```bash
terraform workspace new prod
terraform import -var-file=envs/prod.tfvars module.farm.cloudflare_workers_script.farm '<account_id>/minifarm'
terraform plan -var-file=envs/prod.tfvars
```

The Durable Object class already exists on prod, so `prod.tfvars.example` sets `migrate = false`. Its stored data stays where it is. Apply only when the plan shows no destroy and no replace.

## Notes

- A cron trigger cannot be deleted from Terraform, the provider warns about it. To remove it, delete it in the dashboard.
- Checked with Terraform 1.17.2 and provider 5.29.0: `fmt`, `validate`, a dev plan with AI, Durable Object migration and cron, 4 resources, and a prod plan without the migration.
