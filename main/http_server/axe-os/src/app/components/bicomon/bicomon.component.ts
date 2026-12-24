import { HttpErrorResponse } from '@angular/common/http';
import { Component, OnDestroy, OnInit } from '@angular/core';
import { FormBuilder, FormGroup, Validators } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { catchError, EMPTY, merge, Observable, shareReplay, Subject, switchMap, takeUntil, timer } from 'rxjs';
import { first } from 'rxjs/operators';
import { BicomonShare, BicomonStatus } from 'src/app/generated/models';
import { LoadingService } from 'src/app/services/loading.service';
import { SystemApiService } from 'src/app/services/system.service';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';

const STORED_SECRET = '*****';

@Component({
  selector: 'app-bicomon',
  templateUrl: './bicomon.component.html',
  styleUrls: ['./bicomon.component.scss'],
  standalone: false
})
export class BicomonComponent implements OnInit, OnDestroy {
  public form?: FormGroup;
  public status$: Observable<BicomonStatus>;
  public shares$: Observable<BicomonShare[]>;

  private refresh$ = new Subject<void>();
  private destroy$ = new Subject<void>();

  constructor(
    private fb: FormBuilder,
    private systemService: SystemApiService,
    private toastr: ToastrService,
    private loadingService: LoadingService
  ) {
    this.status$ = this.poll(() => this.systemService.getBicomonStatus());
    this.shares$ = this.poll(() => this.systemService.getBicomonShares());
  }

  ngOnInit() {
    this.status$
      .pipe(first(), this.loadingService.lockUIUntilComplete())
      .subscribe(status => {
        this.form = this.fb.group({
          bicomonUrl: [status.url, [Validators.pattern(/^\s*(https:\/\/\S+)?\s*$/), Validators.maxLength(128)]],
          bicomonBypass: [status.bypassSet ? STORED_SECRET : '', [Validators.maxLength(128)]]
        });
      });
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }

  public requestLogin() {
    this.systemService.requestBicomonLogin().subscribe({
      next: status => {
        const url = this.form?.get('bicomonUrl');
        if (url?.pristine && status.url) url.setValue(status.url);
        this.refresh$.next();
      },
      error: (err: HttpErrorResponse) => this.toastr.error(`Could not ask for a login number. ${getHttpErrorMessage(err)}`)
    });
  }

  public minutesLeft(status: BicomonStatus): number {
    return Math.ceil((status.login.secondsLeft ?? 0) / 60);
  }

  public loginMessage(status: BicomonStatus): string {
    const { state, message, address, status: code = 0 } = status.login;
    if (state === 'waiting') return 'Waiting for a share of difficulty 100K or more. This takes about 7 minutes at 1 TH/s, and the number then appears here.';
    if (state === 'guest') return `Connected. Another miner was connected to ${address} first, so get the login number there. This miner adds cards to the same address.`;
    if (state !== 'error') return '';
    if (message) return message;
    if (code === -1) return 'Server not reached. Please try again.';
    if ((code >= 300 && code < 400) || code === 401 || code === 403) return `Server is locked (${code}). Check the bypass value.`;
    if (code === 404) return 'This server does not offer login numbers (404). Check the server address.';
    return `Server error (${code}). Please try again.`;
  }

  public save() {
    const update: Record<string, string> = {};
    for (const [name, control] of Object.entries(this.form!.controls)) {
      const value = (control.value ?? '').trim();
      if (control.dirty && value !== STORED_SECRET) {
        update[name] = value;
      }
    }

    this.systemService.updateSystem('', update)
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: () => {
          this.toastr.success('Saved Bicomon settings');
          this.form!.markAsPristine();
          this.refresh$.next();
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Could not save. ${getHttpErrorMessage(err)}`);
        }
      });
  }

  public uploadState(status: BicomonStatus): string {
    if (!status.url || !status.keySet) return 'Not connected. Get a login number to start sending shares.';
    if (status.lastStatus === 0) return 'Ready. Waiting for the next share.';
    if (status.lastStatus >= 200 && status.lastStatus < 300) return 'Working. The last share was sent.';
    if (status.lastStatus === -1) return 'Server not reached. Trying again.';
    if (status.lastStatus === 401 || status.lastStatus === 403) return `Server refused this miner (${status.lastStatus}). Get a new login number or check the bypass value.`;
    if (status.lastStatus >= 300 && status.lastStatus < 400) return `Server is locked (${status.lastStatus}). Check the server address and bypass value.`;
    if (status.lastStatus === 404) return 'Not a Bicomon server (404). Check the server address.';
    return `Server error (${status.lastStatus}).`;
  }

  private poll<T>(request: () => Observable<T>): Observable<T> {
    return merge(timer(0, 5000), this.refresh$).pipe(
      switchMap(() => request().pipe(catchError(() => EMPTY))),
      shareReplay({ refCount: true, bufferSize: 1 }),
      takeUntil(this.destroy$)
    );
  }
}
