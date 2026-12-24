import { CommonModule } from '@angular/common';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { ReactiveFormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { firstValueFrom, of } from 'rxjs';
import { BicomonStatus } from 'src/app/generated/models';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { SystemApiService } from 'src/app/services/system.service';
import { BicomonComponent } from './bicomon.component';

describe('BicomonComponent', () => {
  const status: BicomonStatus = { url: 'https://example.com', keySet: true, bypassSet: false, found: 2, sent: 1, lastStatus: 200, login: { state: 'none' } };
  let component: BicomonComponent;
  let fixture: ComponentFixture<BicomonComponent>;
  let systemService: jasmine.SpyObj<SystemApiService>;

  beforeEach(async () => {
    systemService = jasmine.createSpyObj('SystemApiService', ['getBicomonStatus', 'getBicomonShares', 'requestBicomonLogin', 'updateSystem']);
    systemService.getBicomonStatus.and.returnValue(of(status));
    systemService.getBicomonShares.and.returnValue(of([]));
    systemService.requestBicomonLogin.and.returnValue(of({ ...status, login: { state: 'waiting' } }));
    systemService.updateSystem.and.returnValue(of(undefined));

    await TestBed.configureTestingModule({
      declarations: [BicomonComponent],
      imports: [CommonModule, ReactiveFormsModule, DiffSuffixPipe],
      providers: [
        { provide: SystemApiService, useValue: systemService },
        { provide: ToastrService, useValue: jasmine.createSpyObj('ToastrService', ['success', 'error']) }
      ],
      schemas: [NO_ERRORS_SCHEMA]
    }).compileComponents();

    fixture = TestBed.createComponent(BicomonComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
    await firstValueFrom(component.status$);
  });

  afterEach(() => fixture.destroy());

  it('should send only changed fields', () => {
    const key = component.form!.get('bicomonBypass')!;
    expect(key.value).toBe('');

    key.setValue(' test ');
    key.markAsDirty();
    component.save();

    expect(systemService.updateSystem).toHaveBeenCalledOnceWith('', { bicomonBypass: 'test' });
  });

  it('should show the login number only while there is one', () => {
    fixture.detectChanges();
    expect(fixture.nativeElement.querySelector('.bicomon-code')).toBeNull();

    systemService.getBicomonStatus.and.returnValue(of({ ...status, login: { state: 'code', code: '012345', secondsLeft: 541, address: 'bc1qexample' } }));
    fixture.nativeElement.querySelector('button').click();
    fixture.detectChanges();

    expect(systemService.requestBicomonLogin).toHaveBeenCalledTimes(1);
    expect(fixture.nativeElement.querySelector('.bicomon-code').textContent).toBe('012345');
    expect(fixture.nativeElement.textContent).toContain('bc1qexample');
    expect(fixture.nativeElement.textContent).toContain('10 min');
  });

  it('should explain why there is no login number', () => {
    const message = (login: BicomonStatus['login']) => component.loginMessage({ ...status, login });
    expect(message({ state: 'none' })).toBe('');
    expect(message({ state: 'waiting' })).toContain('100K');
    expect(message({ state: 'guest', address: 'bc1qexample' })).toContain('bc1qexample');
    expect(message({ state: 'error', status: 400, message: 'Too old.' })).toBe('Too old.');
    expect(message({ state: 'error', status: 302 })).toContain('locked');
    expect(message({ state: 'error', status: -1 })).toContain('not reached');
  });

  it('should only accept https addresses', () => {
    const url = component.form!.get('bicomonUrl')!;
    url.setValue('http://example.com');
    expect(url.valid).toBeFalse();
    url.setValue('');
    expect(url.valid).toBeTrue();
  });

  it('should explain the upload state', () => {
    expect(component.uploadState(status)).toContain('Working');
    expect(component.uploadState({ ...status, keySet: false })).toContain('Not connected');
    expect(component.uploadState({ ...status, lastStatus: 401 })).toContain('refused');
    expect(component.uploadState({ ...status, lastStatus: 302 })).toContain('locked');
    expect(component.uploadState({ ...status, lastStatus: -1 })).toContain('not reached');
  });
});
