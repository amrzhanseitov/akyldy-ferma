# Terraform for the farm Worker

This folder describes the Cloudflare part of Akyldy Ferma: the Worker that runs the Telegram bot, takes readings from the laptop and calls the AI model. Terraform 1.6 or newer, Cloudflare provider 5.29.

## What it creates

- `cloudflare_workers_script`: the Worker code from `worker/src/index.js`, its secrets and variables, Workers Logs turned on.
- `cloudflare_workers_script_subdomain`: the public `workers.dev` URL.
- `cloudflare_workers_kv_namespace`: storage for farm state, only if `kv_binding` is set.
- `cloudflare_workers_cron_trigger`: the daily report, only if `report_cron` is set. 9:00 in Almaty is `0 4 * * *` in UTC.
- Workers AI binding, only if `ai_binding` is set.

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
    ├── main.tf          script, subdomain, KV, cron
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
| `kv_binding` | name of the KV binding, null turns KV off |
| `ai_binding` | name of the Workers AI binding, null turns it off |
| `report_cron` | cron in UTC, null turns it off |

| Output | Meaning |
|---|---|
| `script_name` | deployed Worker name |
| `url` | public URL, goes into `FERMA_CLOUD` on the laptop |
| `kv_namespace_id` | ID of the state namespace |

## Environments and state

There are two workspaces, `dev` and `prod`. Each has its own state in `terraform.tfstate.d/<env>/`, which is kept locally and never committed: `.gitignore` excludes `*.tfstate` and `.terraform/`. The dev Worker is called `minifarm-dev`, the prod one `minifarm`. A guard in `main.tf` stops the run if `env` in the tfvars file does not match the selected workspace.

Secrets live only in `envs/dev.tfvars` and `envs/prod.tfvars`. Those files are ignored by git, only the `.example` files are committed.

## Run from an empty account

1. Create an API token in the Cloudflare dashboard with the Workers Scripts Edit and Workers KV Storage Edit permissions.
2. Put the Worker code into `worker/src/index.js`.
3. Copy `envs/dev.tfvars.example` to `envs/dev.tfvars` and fill it in. Secret names must match what the Worker code reads.
4. Run:

```bash
export TF_VAR_cloudflare_api_token=...
terraform init
terraform workspace new dev
terraform plan -var-file=envs/dev.tfvars -out=dev.plan
terraform apply dev.plan
```

5. Set the Telegram webhook to the new URL from the `worker_url` output.

## Take over the running prod Worker

The prod Worker already exists, so it has to be imported before the first apply, otherwise Terraform would try to create it again.

```bash
terraform workspace new prod
terraform import -var-file=envs/prod.tfvars module.farm.cloudflare_workers_script.farm '<account_id>/minifarm'
terraform plan -var-file=envs/prod.tfvars
```

If the Worker already uses a KV namespace, import it too, with the ID `<account_id>/<namespace_id>`, so its data is kept. Apply only when the plan shows no destroy and no replace.

## Notes

- A cron trigger cannot be deleted from Terraform, the provider warns about it. To remove it, delete it in the dashboard.
- Checked with Terraform 1.17.2 and provider 5.29.0: `fmt`, `validate`, and `plan` for dev with all options on and for prod with options off.
