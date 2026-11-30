variable "cloudflare_api_token" {
  description = "API token with the Workers Scripts Edit permission"
  type        = string
  sensitive   = true
}

variable "account_id" {
  description = "Cloudflare account ID"
  type        = string
}

variable "workers_subdomain" {
  description = "workers.dev subdomain of the account"
  type        = string
}

variable "env" {
  description = "Environment, must match the selected workspace"
  type        = string

  validation {
    condition     = contains(["dev", "prod"], var.env)
    error_message = "env must be dev or prod."
  }
}

variable "name" {
  description = "Base Worker name. prod uses it as is, dev adds -dev"
  type        = string
  default     = "minifarm"
}

variable "script_file" {
  description = "Path to the Worker code relative to this folder"
  type        = string
  default     = "../worker/src/index.js"
}

variable "secrets" {
  description = "Worker secrets: bot token, farm access key and others, named as in the Worker code"
  type        = map(string)
  sensitive   = true
  default     = {}
}

variable "vars" {
  description = "Plain Worker variables"
  type        = map(string)
  default     = {}
}

variable "durable_object" {
  description = "Durable Object binding and class from the Worker code, null if the Worker has none"
  type = object({
    binding    = string
    class_name = string
    migrate    = optional(bool, true)
  })
  default = null
}

variable "ai_binding" {
  description = "Binding name for Workers AI, null if the Worker calls another AI API"
  type        = string
  default     = null
}

variable "report_cron" {
  description = "Daily report schedule in UTC, null turns it off"
  type        = string
  default     = null
}
