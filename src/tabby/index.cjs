const { execFile, spawn } = require('node:child_process')
const { randomBytes } = require('node:crypto')
const { createConnection } = require('node:net')
const { dirname, resolve } = require('node:path')
const { promisify } = require('node:util')
const { shell } = require('electron')
const { Component, Inject, Injector, NgModule } = require('@angular/core')
const { CommonModule } = require('@angular/common')
const { FormsModule } = require('@angular/forms')
const core = require('tabby-core')
const terminal = require('tabby-terminal')
const { SettingsTabProvider } = require('tabby-settings')

const root = resolve(dirname(process.execPath), '..', '..')
const program = resolve(root, 'Kapsel.exe')
const run = promisify(execFile)
const profileId = 'kapsel:vm'
let activeSession

function openConsole(pipe, controller) {
    return new Promise((resolve, reject) => {
        let socket
        let retry
        const finish = (error) => {
            clearTimeout(retry)
            controller.off('exit', exited)
            controller.off('error', finish)
            if (error) {
                socket?.destroy()
                reject(error)
            } else {
                resolve(socket)
            }
        }
        const exited = (code) => finish(new Error(code === 2 ? '已有虚拟机在运行。' : '虚拟机未能打开终端。'))
        const connect = () => {
            socket = createConnection(pipe)
            socket.once('connect', () => finish())
            socket.once('error', (error) => {
                if (error.code === 'ENOENT' || error.code === 'EBUSY') {
                    retry = setTimeout(connect, 100)
                } else {
                    finish(error)
                }
            })
        }
        controller.once('exit', exited)
        controller.once('error', finish)
        connect()
    })
}

class KapselSession extends terminal.BaseSession {
    constructor(logger) {
        super(logger)
        this.middleware.push(new terminal.UTF8SplitterMiddleware())
    }

    async start() {
        const token = randomBytes(16).toString('hex')
        this.controller = spawn(program, ['--console', token], {
            cwd: root,
            windowsHide: true,
            stdio: ['pipe', 'ignore', 'ignore'],
        })
        this.controller.stdin.on('error', () => {})
        this.socket = await openConsole('\\\\.\\pipe\\kapsel-console-' + token, this.controller)
        this.open = true
        this.socket.on('data', data => this.emitOutput(data))
        this.socket.on('error', error => this.logger.warn(error.message))
        this.controller.once('exit', () => {
            this.socket.destroy()
            if (activeSession === this) activeSession = undefined
            if (this.open) void this.destroy()
        })
    }

    resize(columns, rows) {
        if (this.open && !this.stopping && columns > 0 && columns <= 65535 && rows > 0 && rows <= 65535) {
            this.controller.stdin.write(String(columns * 65536 + rows) + '\n')
        }
    }

    write(data) {
        if (this.open && !this.stopping && !this.socket.destroyed) this.socket.write(data)
    }

    kill() {
        if (this.stopping) return
        this.stopping = true
        this.controller?.stdin.end('shutdown\n')
    }

    async gracefullyKillProcess() { this.kill() }
    supportsWorkingDirectory() { return false }
    async getWorkingDirectory() { return null }
}

class KapselTab extends terminal.BaseTerminalTabComponent {
    constructor(injector) {
        super(injector)
        this.sessionLog = injector.get(core.LogService).create('kapsel')
    }

    onFrontendReady() {
        super.onFrontendReady()
        this.setTitle(this.profile.name)
        if (activeSession) {
            this.write('\r\n已有虚拟机会话。\r\n')
            return
        }
        const session = new KapselSession(this.sessionLog)
        activeSession = session
        this.setSession(session)
        this.startSpinner('正在启动虚拟机…')
        session.start().then(() => {
            if (this.session !== session) return
            this.stopSpinner()
            session.resize(this.size.columns, this.size.rows)
            session.releaseInitialDataBuffer()
        }).catch(error => {
            if (activeSession === session) activeSession = undefined
            if (this.session !== session) return
            this.stopSpinner()
            this.setSession(null)
            this.write('\r\n' + error.message + '\r\n')
            void session.destroy()
        })
    }

    async destroy() {
        if (this.session && !this.session.open) this.session.kill()
        await super.destroy()
    }
}
Inject(Injector)(KapselTab, undefined, 0)
Component({
    selector: 'kapsel-terminal-tab',
    template: terminal.BaseTerminalTabComponent.template,
    styles: terminal.BaseTerminalTabComponent.styles,
    animations: terminal.BaseTerminalTabComponent.animations,
})(KapselTab)

class KapselProfiles extends core.ProfileProvider {
    id = 'kapsel'
    name = 'Kapsel'

    constructor(app) {
        super()
        this.app = app
    }

    async getBuiltinProfiles() {
        return [{
            id: profileId,
            type: this.id,
            name: 'Kapsel 虚拟机',
            isBuiltin: true,
            disableDynamicTitle: true,
            behaviorOnSessionEnd: 'close',
            options: {},
        }]
    }

    async getNewTabParameters(profile) {
        const existing = this.app.tabs.find(tab => tab instanceof core.SplitTabComponent &&
            tab.getAllTabs().some(pane => pane instanceof KapselTab && pane.session))
        if (existing) {
            this.app.selectTab(existing)
            return null
        }
        return { type: KapselTab, inputs: { profile } }
    }

    getDescription() { return 'kapsel.yml' }
}

class KapselSettings {
    async ngOnInit() {
        try {
            const { stdout } = await run(program, ['--settings-get'], { windowsHide: true })
            const [cpus, memory, whpx, debug] = stdout.trim().split(/\s+/).map(Number)
            this.options = { cpus, memory, whpx: !!whpx, debug: !!debug }
        } catch {
            this.status = '无法读取设置。'
        }
    }

    async save() {
        this.saving = true
        try {
            const { cpus, memory, whpx, debug } = this.options
            await run(program, ['--settings-set', String(cpus), String(memory),
                String(Number(whpx)), String(Number(debug))], { windowsHide: true })
            this.status = '已保存，下次启动时生效。'
        } catch {
            this.status = '无法保存设置。'
        } finally {
            this.saving = false
        }
    }

    openLogs() {
        return shell.openPath(resolve(root, 'data', 'logs')).then(error => {
            if (error) this.status = '无法打开日志目录。'
        })
    }

    shutdown() {
        activeSession?.kill()
        this.status = '已请求关机。'
    }

    get running() { return activeSession?.open && !activeSession.stopping }
}
Component({
    selector: 'kapsel-settings',
    template: `
        <form *ngIf="options as vm" #form="ngForm" (ngSubmit)="save()">
            <div class="form-line">
                <label class="header" for="kapsel-cpus">虚拟 CPU</label>
                <input id="kapsel-cpus" class="form-control" type="number" name="cpus"
                    [(ngModel)]="vm.cpus" min="1" max="64" required>
            </div>
            <div class="form-line">
                <label class="header" for="kapsel-memory">内存（MiB）</label>
                <input id="kapsel-memory" class="form-control" type="number" name="memory"
                    [(ngModel)]="vm.memory" min="256" max="262144" required>
            </div>
            <div class="form-line">
                <label class="header" for="kapsel-whpx">优先使用 WHPX</label>
                <toggle id="kapsel-whpx" name="whpx" [(ngModel)]="vm.whpx"></toggle>
            </div>
            <div class="form-line">
                <label class="header" for="kapsel-debug">记录调试日志</label>
                <toggle id="kapsel-debug" name="debug" [(ngModel)]="vm.debug"></toggle>
            </div>
            <button type="submit" class="btn btn-primary" [disabled]="saving || form.invalid">保存</button>
        </form>
        <div class="mt-4">
            <button class="btn btn-secondary me-2" (click)="openLogs()">打开日志目录</button>
            <button class="btn btn-secondary" [disabled]="!running" (click)="shutdown()">关机</button>
        </div>
        <p class="mt-3" role="status" *ngIf="status">{{status}}</p>
    `,
})(KapselSettings)

class KapselSettingsProvider extends SettingsTabProvider {
    id = 'kapsel'
    icon = 'microchip'
    title = '虚拟机'
    prioritized = true
    getComponentType() { return KapselSettings }
}

class KapselPlugin {}
NgModule({
    imports: [CommonModule, FormsModule, core.default, terminal.default],
    declarations: [KapselTab, KapselSettings],
    providers: [
        { provide: core.ProfileProvider, useClass: KapselProfiles, deps: [core.AppService], multi: true },
        { provide: SettingsTabProvider, useClass: KapselSettingsProvider, multi: true },
    ],
})(KapselPlugin)
exports.default = KapselPlugin
