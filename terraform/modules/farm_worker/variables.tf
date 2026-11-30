variable "account_id" {
  description = "Cloudflare account ID"
  type        = string
}

variable "script_name" {
  description = "Worker name, it becomes the first part of the workers.dev URL"
  type        = string
}

variable "workers_subdomain" {
  description = "workers.dev subdomain of the account, used only to build the output URL"
  type        = string
}

variable "script_file" {
  description = "Path to the Worker code, an ES module"
  type        = string
}

variable "main_module" {
  description = "File name of the main module inside the upload"
  type        = string
  default     = "index.js"
}

variable "compatibility_date" {
  description = "Workers runtime compatibility date"
  type        = string
  default     = "2025-09-01"
}

variable "secrets" {
  description = "Secret bindings: name as the Worker code reads it, value"
  type        = map(string)
  sensitive   = true
  default     = {}
}

variable "vars" {
  description = "Plain text bindings: name, value"
  type        = map(string)
  default     = {}
}

variable "durable_object" {
  description = "Durable Object that keeps the PIN, chats, command queue and last readings. migrate = false when the class already exists"
  type = object({
    binding    = string
    class_name = string
    migrate    = optional(bool, true)
  })
  default = null
}

variable "ai_binding" {
  description = "If set, Workers AI is bound under this name"
  type        = string
  default     = null
}

variable "report_cron" {
  description = "Cron for the daily report in UTC, null turns it off. 9:00 in Almaty is 0 4 * * *"
  type        = string
  default     = null
}
